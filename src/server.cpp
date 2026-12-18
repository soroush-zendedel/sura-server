#include "sura-server/protocol_core.hpp"
#include "sura-server/runtime.hpp"

#include <boost/asio.hpp>
#include <boost/asio/strand.hpp>
#include <boost/beast.hpp>
#include <boost/json.hpp>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <condition_variable>
#include <csignal>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace net = boost::asio;
namespace beast = boost::beast;
namespace websocket = beast::websocket;
namespace http = beast::http;
namespace json = boost::json;
using tcp = net::ip::tcp;

namespace sura_server {
namespace {

constexpr std::size_t kMaxConnections = 32;
constexpr std::size_t kMaxMessageBytes = 64 * 1024;
constexpr std::size_t kDefaultMaxQueuedAudioBytes = 1024 * 1024;
constexpr std::size_t kMaxQueuedControlBytes = 64 * 1024;
constexpr int kSocketSendBufferBytes = 16 * 1024;
constexpr char kSubprotocol[] = "sura.tts.v1";
volatile std::sig_atomic_t stop_requested = 0;

void request_stop(int) { stop_requested = 1; }

struct ServerConfig {
    std::string talker;
    std::string codec;
    std::string reference_wav;
    std::string persona_id = "default";
    std::string bind_address = "127.0.0.1";
    unsigned short port = 1129;
    RuntimeConfig runtime;
    int cpu_threads = 0;
    int codec_threads = 0;
    int stream_frames = 0;
    std::size_t max_queued_audio_bytes = kDefaultMaxQueuedAudioBytes;
    unsigned websocket_idle_timeout_seconds = 300;
};

struct SharedServer {
    NativeRuntime runtime;
    std::vector<float> reference_audio;
    std::string persona_id;
    std::string startup_error;
    bool ready = false;
    std::size_t max_queued_audio_bytes = kDefaultMaxQueuedAudioBytes;
    unsigned websocket_idle_timeout_seconds = 300;
    CoreLimits limits;
    std::shared_ptr<InferenceAdmission> admission = std::make_shared<InferenceAdmission>();
    std::atomic<std::size_t> connections{0};
    std::atomic<std::size_t> active_workers{0};
};

struct TurnWork {
    explicit TurnWork(std::string value) : id(std::move(value)) {}
    std::string id;
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<std::string> input;
    std::size_t input_bytes = 0;
    bool input_ended = false;
    std::atomic<bool> cancel{false};
    std::atomic<bool> output_backpressure{false};
};

struct Outgoing {
    std::string turn_id;
    bool binary = false;
    std::vector<std::uint8_t> payload;
    std::size_t audio_bytes = 0;
    std::size_t control_bytes = 0;
};

std::vector<float> read_reference_wav(const std::string & path) {
    std::error_code size_error;
    const auto file_size = std::filesystem::file_size(path, size_error);
    if (size_error || file_size > 20 * 1024 * 1024) {
        throw std::runtime_error("reference WAV is unavailable or exceeds the 20 MiB limit");
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot open reference WAV");
    std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(file)), {});
    if (data.size() < 44 || std::string(data.begin(), data.begin() + 4) != "RIFF" ||
        std::string(data.begin() + 8, data.begin() + 12) != "WAVE") {
        throw std::runtime_error("reference must be a RIFF/WAVE PCM16 file");
    }
    auto u16 = [&data](std::size_t i) -> std::uint16_t {
        if (i + 2 > data.size()) throw std::runtime_error("truncated WAV header");
        return static_cast<std::uint16_t>(data[i] | (std::uint16_t(data[i + 1]) << 8));
    };
    auto u32 = [&data](std::size_t i) -> std::uint32_t {
        if (i + 4 > data.size()) throw std::runtime_error("truncated WAV header");
        return std::uint32_t(data[i]) | (std::uint32_t(data[i + 1]) << 8) |
               (std::uint32_t(data[i + 2]) << 16) | (std::uint32_t(data[i + 3]) << 24);
    };
    std::uint16_t format = 0, channels = 0, bits = 0;
    std::uint32_t rate = 0;
    std::size_t pcm_offset = 0, pcm_size = 0;
    for (std::size_t pos = 12; pos + 8 <= data.size();) {
        const std::string chunk(data.begin() + pos, data.begin() + pos + 4);
        const std::size_t size = u32(pos + 4);
        const std::size_t start = pos + 8;
        if (size > data.size() - start) throw std::runtime_error("truncated WAV chunk");
        if (chunk == "fmt ") {
            if (size < 16) throw std::runtime_error("invalid WAV format chunk");
            format = u16(start);
            channels = u16(start + 2);
            rate = u32(start + 4);
            bits = u16(start + 14);
        } else if (chunk == "data") {
            pcm_offset = start;
            pcm_size = size;
        }
        pos = start + size + (size & 1U);
    }
    if (format != 1 || channels != 1 || rate != 24000 || bits != 16 || pcm_size < 2 || (pcm_size & 1U)) {
        throw std::runtime_error("reference WAV must be mono, 24 kHz, signed PCM16 little-endian");
    }
    std::vector<float> samples(pcm_size / 2);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const std::int16_t sample = static_cast<std::int16_t>(u16(pcm_offset + i * 2));
        samples[i] = static_cast<float>(sample) / 32768.0f;
    }
    return samples;
}

json::object error_event(std::string code, std::string message, const std::string & turn_id = {}) {
    json::object event{{"type", "error"}, {"code", std::move(code)}, {"message", std::move(message)}};
    if (!turn_id.empty()) event["turn_id"] = turn_id;
    return event;
}

class Session : public std::enable_shared_from_this<Session> {
public:
    Session(tcp::socket socket, std::shared_ptr<SharedServer> server, net::io_context & ioc)
        : ws_(std::move(socket)), strand_(net::make_strand(ioc)), server_(std::move(server)),
          core_(server_->limits, server_->admission) {
        core_.set_service_state(server_->ready ? ServiceState::ready : ServiceState::loading);
        ws_.read_message_max(kMaxMessageBytes);
    }

    void start() {
        auto self = shared_from_this();
        http::async_read(ws_.next_layer(), http_buffer_, request_, net::bind_executor(
            strand_, [self](beast::error_code ec, std::size_t) {
                if (ec) return self->close();
                if (self->request_.target() != "/v1/tts" ||
                    self->request_[http::field::sec_websocket_protocol] != kSubprotocol) {
                    self->rejection_.version(11);
                    self->rejection_.result(http::status::bad_request);
                    self->rejection_.body() = "expected WebSocket path /v1/tts and subprotocol sura.tts.v1";
                    self->rejection_.prepare_payload();
                    http::async_write(self->ws_.next_layer(), self->rejection_, net::bind_executor(
                        self->strand_, [self](beast::error_code, std::size_t) { self->close(); }));
                    return;
                }
                websocket::stream_base::timeout timeouts;
                timeouts.handshake_timeout = std::chrono::seconds(30);
                timeouts.idle_timeout = std::chrono::seconds(self->server_->websocket_idle_timeout_seconds);
                timeouts.keep_alive_pings = true;
                self->ws_.set_option(timeouts);
                self->ws_.set_option(websocket::stream_base::decorator([](websocket::response_type & response) {
                    response.set(http::field::sec_websocket_protocol, kSubprotocol);
                    response.set(http::field::server, "sura-server");
                }));
                self->ws_.async_accept(self->request_, net::bind_executor(self->strand_,
                    [self](beast::error_code accept_ec) {
                        if (accept_ec) return self->close();
                        if (self->server_->ready) {
                            self->enqueue_json(json::object{{"type", "ready"}, {"protocol_version", 1},
                                                            {"sample_rate", 24000}, {"channels", 1},
                                                            {"encoding", "s16le"}});
                        } else {
                            self->enqueue_json(json::object{{"type", "not_ready"},
                                                            {"code", "model_unavailable"},
                                                            {"message", self->server_->startup_error},
                                                            {"protocol_version", 1}});
                        }
                        self->read();
                    }));
            }));
    }

    void shutdown() {
        auto self = shared_from_this();
        net::post(strand_, [self] { self->connected_ = false; self->close(); });
    }

private:
    void read() {
        auto self = shared_from_this();
        ws_.async_read(read_buffer_, net::bind_executor(strand_, [self](beast::error_code ec, std::size_t) {
            if (ec) {
                self->connected_ = false;
                if (self->current_) self->current_->cancel.store(true, std::memory_order_relaxed);
                self->close();
                return;
            }
            const bool is_text = self->ws_.got_text();
            const auto body = beast::buffers_to_string(self->read_buffer_.data());
            self->read_buffer_.consume(self->read_buffer_.size());
            if (!is_text) {
                self->enqueue_json(error_event("invalid_message", "control messages must be JSON text"));
            } else {
                self->handle_json(body);
            }
            self->read();
        }));
    }

    void handle_json(const std::string & body) {
        beast::error_code parse_ec;
        const auto value = json::parse(body, parse_ec);
        if (parse_ec || !value.is_object()) {
            enqueue_json(error_event("invalid_message", "expected a JSON object"));
            return;
        }
        const auto & object = value.as_object();
        const auto type_it = object.find("type");
        const auto id_it = object.find("turn_id");
        if (type_it == object.end() || !type_it->value().is_string() ||
            id_it == object.end() || !id_it->value().is_string()) {
            enqueue_json(error_event("invalid_message", "type and turn_id strings are required"));
            return;
        }
        const auto & json_type = type_it->value().as_string();
        const auto & json_id = id_it->value().as_string();
        const std::string type(json_type.data(), json_type.size());
        const std::string id(json_id.data(), json_id.size());
        if (type == "start") {
            if (current_) {
                enqueue_json(error_event("busy", "this connection already has an active turn", id));
                return;
            }
            if (const auto p = object.find("persona_id"); p != object.end() &&
                (!p->value().is_string() || p->value().as_string() != server_->persona_id)) {
                enqueue_json(error_event("unknown_persona", "requested persona is not configured", id));
                return;
            }
            if (const auto e = object.find("emotion_id"); e != object.end() &&
                (!e->value().is_string() || e->value().as_string() != "neutral")) {
                enqueue_json(error_event("unknown_profile", "only the configured neutral profile is available", id));
                return;
            }
            const auto result = core_.start(id);
            if (result != CoreStatus::accepted) {
                enqueue_json(error_event(to_string(result), "turn could not be started", id));
                return;
            }
            current_ = std::make_shared<TurnWork>(id);
            enqueue_json(json::object{{"type", "turn_accepted"}, {"turn_id", id}});
            launch_worker(current_);
            return;
        }
        if (!current_ || current_->id != id) {
            enqueue_json(error_event("unknown_turn", "turn_id is not active on this connection", id));
            return;
        }
        if (type == "text") {
            const auto text_it = object.find("text");
            if (text_it == object.end() || !text_it->value().is_string()) {
                enqueue_json(error_event("invalid_message", "text must be a string", id));
                return;
            }
            const auto & json_text = text_it->value().as_string();
            const std::string text(json_text.data(), json_text.size());
            auto task = current_;
            std::lock_guard<std::mutex> lock(task->mutex);
            if (task->input_bytes + text.size() > server_->limits.max_pending_text_bytes) {
                enqueue_json(error_event("input_backpressure", "pending text limit exceeded", id));
                return;
            }
            const auto result = core_.append_text(id, text);
            if (result != CoreStatus::accepted) {
                enqueue_json(error_event(to_string(result), "text was rejected", id));
                return;
            }
            auto accepted = core_.take_text(id);
            task->input_bytes += accepted->size();
            task->input.push_back(std::move(*accepted));
            task->cv.notify_one();
            return;
        }
        if (type == "end") {
            const auto result = core_.end_input(id);
            if (result != CoreStatus::accepted) enqueue_json(error_event(to_string(result), "input could not be ended", id));
            else {
                std::lock_guard<std::mutex> lock(current_->mutex);
                current_->input_ended = true;
                current_->cv.notify_one();
            }
            return;
        }
        if (type == "cancel") {
            const auto result = core_.request_cancel(id);
            if (result != CoreStatus::accepted) {
                enqueue_json(error_event(to_string(result), "turn could not be cancelled", id));
                return;
            }
            auto task = current_;
            task->cancel.store(true, std::memory_order_relaxed);
            {
                std::lock_guard<std::mutex> lock(task->mutex);
                task->input.clear();
                task->input_bytes = 0;
                task->cv.notify_one();
            }
            cancel_waiting_ = true;
            maybe_finish_cancel();
            return;
        }
        enqueue_json(error_event("unknown_type", "supported types are start, text, end, cancel", id));
    }

    void launch_worker(const std::shared_ptr<TurnWork> & task) {
        auto self = shared_from_this();
        worker_done_ = false;
        cancel_waiting_ = false;
        server_->active_workers.fetch_add(1, std::memory_order_relaxed);
        worker_thread_ = std::thread([self, task] { self->run_turn(task); });
    }

    void run_turn(const std::shared_ptr<TurnWork> & task) {
        std::string pending;
        std::uint32_t sequence = 0;
        std::string failure;
        int status = 0;
        auto synthesize = [&](const std::string & segment) {
            if (segment.empty() || task->cancel.load(std::memory_order_relaxed)) return true;
                status = server_->runtime.synthesize_stream(segment, server_->reference_audio, task->cancel,
                [self = shared_from_this(), task, &sequence](const float * samples, int count) {
                    if (task->cancel.load(std::memory_order_relaxed)) return false;
                    const auto pcm_bytes = static_cast<std::size_t>(std::max(count, 0)) * 2;
                    const auto queued_bytes = 11 + task->id.size() + pcm_bytes;
                    if (!self->reserve_audio(queued_bytes)) {
                        task->output_backpressure.store(true, std::memory_order_relaxed);
                        return false;
                    }
                    try {
                        auto frame = self->make_audio_frame(task->id, sequence++, samples, count);
                        frame.audio_bytes = queued_bytes;
                        net::post(self->strand_, [self, task, frame = std::move(frame)]() mutable {
                            if (!self->connected_ || task->cancel.load(std::memory_order_relaxed)) {
                                self->release_audio(frame.audio_bytes);
                                return;
                            }
                            self->outgoing_.push_back(std::move(frame));
                            self->write();
                        });
                    } catch (...) {
                        self->release_audio(queued_bytes);
                        throw;
                    }
                    return true;
                }, failure);
            return status == 0;
        };

        for (;;) {
            std::string next;
            bool ended = false;
            {
                std::unique_lock<std::mutex> lock(task->mutex);
                task->cv.wait(lock, [&] { return task->cancel.load(std::memory_order_relaxed) ||
                                                 !task->input.empty() || task->input_ended; });
                if (task->cancel.load(std::memory_order_relaxed)) break;
                if (!task->input.empty()) {
                    next = std::move(task->input.front());
                    task->input.pop_front();
                    task->input_bytes -= next.size();
                } else {
                    ended = task->input_ended;
                }
            }
            pending += next;
            for (;;) {
                const auto lf_delimiter = pending.find("\n\n");
                const auto crlf_delimiter = pending.find("\r\n\r\n");
                const bool crlf = crlf_delimiter != std::string::npos &&
                                  (lf_delimiter == std::string::npos || crlf_delimiter <= lf_delimiter);
                const auto delimiter = crlf ? crlf_delimiter : lf_delimiter;
                if (delimiter == std::string::npos) break;
                std::string paragraph = pending.substr(0, delimiter);
                pending.erase(0, delimiter + (crlf ? 4 : 2));
                if (!synthesize(paragraph)) break;
            }
            if (status != 0 || task->cancel.load(std::memory_order_relaxed)) break;
            if (ended) {
                if (!synthesize(pending)) break;
                break;
            }
        }
        auto self = shared_from_this();
        net::post(strand_, [self, task, status, failure = std::move(failure)]() mutable {
            self->worker_finished(task, status, std::move(failure));
        });
    }

    Outgoing make_audio_frame(const std::string & id, std::uint32_t sequence,
                              const float * samples, int count) {
        Outgoing frame;
        frame.turn_id = id;
        frame.binary = true;
        frame.audio_bytes = static_cast<std::size_t>(std::max(count, 0)) * 2;
        frame.payload.reserve(11 + id.size() + frame.audio_bytes);
        frame.payload.insert(frame.payload.end(), {'S', 'U', 'R', 'A', 1,
            static_cast<std::uint8_t>((id.size() >> 8) & 0xff), static_cast<std::uint8_t>(id.size() & 0xff),
            static_cast<std::uint8_t>((sequence >> 24) & 0xff), static_cast<std::uint8_t>((sequence >> 16) & 0xff),
            static_cast<std::uint8_t>((sequence >> 8) & 0xff), static_cast<std::uint8_t>(sequence & 0xff)});
        frame.payload.insert(frame.payload.end(), id.begin(), id.end());
        for (int i = 0; i < count; ++i) {
            const float clipped = std::max(-1.0f, std::min(1.0f, samples[i]));
            const auto pcm = static_cast<std::int16_t>(clipped < 0 ? clipped * 32768.0f : clipped * 32767.0f);
            const auto bits = static_cast<std::uint16_t>(pcm);
            frame.payload.push_back(static_cast<std::uint8_t>(bits & 0xff));
            frame.payload.push_back(static_cast<std::uint8_t>((bits >> 8) & 0xff));
        }
        return frame;
    }

    bool reserve_audio(std::size_t bytes) {
        auto current = queued_audio_bytes_.load(std::memory_order_relaxed);
        while (current + bytes <= server_->max_queued_audio_bytes) {
            if (queued_audio_bytes_.compare_exchange_weak(current, current + bytes,
                                                          std::memory_order_relaxed)) return true;
        }
        return false;
    }

    void release_audio(std::size_t bytes) {
        queued_audio_bytes_.fetch_sub(bytes, std::memory_order_relaxed);
    }

    void worker_finished(const std::shared_ptr<TurnWork> & task, int status, std::string failure) {
        if (current_ != task) return;
        if (worker_thread_.joinable()) worker_thread_.join();
        server_->active_workers.fetch_sub(1, std::memory_order_relaxed);
        worker_done_ = true;
        if (!connected_) {
            core_.fail(task->id);
            current_.reset();
            return;
        }
        if (task->cancel.load(std::memory_order_relaxed) || cancel_waiting_) {
            maybe_finish_cancel();
            return;
        }
        if (task->output_backpressure.load(std::memory_order_relaxed)) {
            drop_audio(task->id);
            core_.fail(task->id);
            std::cerr << "sura-server output_backpressure limit_bytes="
                      << server_->max_queued_audio_bytes << '\n';
            enqueue_json(error_event("output_backpressure", "audio output queue limit exceeded", task->id));
            current_.reset();
            return;
        }
        if (status != 0) {
            drop_audio(task->id);
            core_.fail(task->id);
            enqueue_json(error_event("inference_failed", failure.empty() ? "native synthesis failed" : failure, task->id));
            current_.reset();
            return;
        }
        if (core_.complete(task->id) != CoreStatus::accepted) {
            core_.fail(task->id);
            enqueue_json(error_event("internal_state", "turn could not be completed", task->id));
        } else {
            enqueue_json(json::object{{"type", "turn_complete"}, {"turn_id", task->id}});
        }
        current_.reset();
    }

    void maybe_finish_cancel() {
        if (!cancel_waiting_ || !worker_done_ || !current_) return;
        drop_audio(current_->id);
        if (writing_turn_ == current_->id) return;
        const auto id = current_->id;
        const auto result = core_.acknowledge_cancel_after_output_fence(id);
        if (result == CoreStatus::accepted) enqueue_json(json::object{{"type", "cancelled"}, {"turn_id", id}});
        else enqueue_json(error_event("cancel_failed", "output fence could not be confirmed", id));
        current_.reset();
        cancel_waiting_ = false;
        worker_done_ = false;
    }

    void drop_audio(const std::string & id) {
        auto it = outgoing_.begin();
        if (writing_ && it != outgoing_.end()) ++it;
        for (; it != outgoing_.end();) {
            if (it->binary && it->turn_id == id) {
                release_audio(it->audio_bytes);
                it = outgoing_.erase(it);
            } else ++it;
        }
    }

    void enqueue_json(json::object event) {
        const auto text = json::serialize(event);
        auto current = queued_control_bytes_.load(std::memory_order_relaxed);
        while (current + text.size() <= kMaxQueuedControlBytes) {
            if (queued_control_bytes_.compare_exchange_weak(current, current + text.size(),
                                                            std::memory_order_relaxed)) break;
        }
        if (current + text.size() > kMaxQueuedControlBytes) {
            connected_ = false;
            close();
            return;
        }
        Outgoing message;
        message.payload.assign(text.begin(), text.end());
        message.control_bytes = text.size();
        outgoing_.push_back(std::move(message));
        write();
    }

    void write() {
        if (writing_ || outgoing_.empty() || !connected_) return;
        writing_ = true;
        writing_turn_ = outgoing_.front().binary ? outgoing_.front().turn_id : std::string{};
        ws_.binary(outgoing_.front().binary);
        auto self = shared_from_this();
        ws_.async_write(net::buffer(outgoing_.front().payload), net::bind_executor(strand_,
            [self](beast::error_code ec, std::size_t) {
                const auto completed_turn = self->writing_turn_;
                if (!self->outgoing_.empty() && self->outgoing_.front().binary)
                    self->release_audio(self->outgoing_.front().audio_bytes);
                else if (!self->outgoing_.empty())
                    self->queued_control_bytes_.fetch_sub(self->outgoing_.front().control_bytes,
                                                          std::memory_order_relaxed);
                if (!self->outgoing_.empty()) self->outgoing_.pop_front();
                self->writing_ = false;
                self->writing_turn_.clear();
                if (ec) {
                    self->connected_ = false;
                    if (self->current_) self->current_->cancel.store(true, std::memory_order_relaxed);
                    self->close();
                    return;
                }
                if (self->cancel_waiting_ && completed_turn == self->current_id()) self->maybe_finish_cancel();
                self->write();
            }));
    }

    std::string current_id() const { return current_ ? current_->id : std::string{}; }

    void close() {
        if (closed_) return;
        closed_ = true;
        connected_ = false;
        if (current_) current_->cancel.store(true, std::memory_order_relaxed);
        if (current_) {
            std::lock_guard<std::mutex> lock(current_->mutex);
            current_->cv.notify_all();
        }
        server_->connections.fetch_sub(1, std::memory_order_relaxed);
        beast::error_code ignored;
        ws_.next_layer().shutdown(tcp::socket::shutdown_both, ignored);
        ws_.next_layer().close(ignored);
    }

    websocket::stream<tcp::socket> ws_;
    net::strand<net::io_context::executor_type> strand_;
    std::shared_ptr<SharedServer> server_;
    ProtocolCore core_;
    beast::flat_buffer http_buffer_;
    beast::flat_buffer read_buffer_;
    http::request<http::string_body> request_;
    http::response<http::string_body> rejection_;
    std::deque<Outgoing> outgoing_;
    std::shared_ptr<TurnWork> current_;
    std::atomic<std::size_t> queued_audio_bytes_{0};
    std::atomic<std::size_t> queued_control_bytes_{0};
    std::string writing_turn_;
    bool writing_ = false;
    bool worker_done_ = false;
    bool cancel_waiting_ = false;
    bool connected_ = true;
    bool closed_ = false;
    std::thread worker_thread_;
};

} // namespace
} // namespace sura_server

namespace {

void print_help() {
    std::cout << "Usage: sura-server --talker FILE --codec FILE --persona-wav FILE [options]\n"
              << "  --persona-id ID       configured persona name (default: default)\n"
              << "  --host ADDRESS        bind address (default: 127.0.0.1)\n"
              << "  --port PORT           WebSocket port (default: 1129)\n"
              << "  --backend cpu|blas    inference backend (default: SURA_BACKEND or cpu)\n"
              << "  --threads N           talker worker override (default: automatic)\n"
              << "  --codec-threads N     codec worker override (default: automatic)\n"
              << "  --stream-frames N     streaming width 1, 2, 4, or 8 (default: 8)\n"
              << "  --max-audio-queue-bytes N maximum queued audio payload (default: 1048576)\n"
              << "  --websocket-idle-timeout-seconds N (default: 300, 0 disables)\n"
              << "  --help                show this help\n";
}

unsigned parse_unsigned(const std::string & value, const char * option) {
    std::size_t parsed = 0;
    const auto result = std::stoul(value, &parsed);
    if (parsed != value.size() || result > std::numeric_limits<unsigned>::max())
        throw std::runtime_error(std::string("invalid value for ") + option);
    return static_cast<unsigned>(result);
}

sura_server::ServerConfig parse_args(int argc, char ** argv) {
    sura_server::ServerConfig config;
    config.runtime = sura_server::RuntimeConfig::from_environment();
    for (int i = 1; i < argc; ++i) {
        const std::string option = argv[i];
        if (option == "--help") {
            print_help();
            std::exit(0);
        }
        if (i + 1 >= argc) throw std::runtime_error("missing value for " + option);
        const std::string value = argv[++i];
        if (option == "--talker") config.talker = value;
        else if (option == "--codec") config.codec = value;
        else if (option == "--persona-wav") config.reference_wav = value;
        else if (option == "--persona-id") config.persona_id = value;
        else if (option == "--host") config.bind_address = value;
        else if (option == "--port") {
            const auto port = parse_unsigned(value, "--port");
            if (port == 0 || port > 65535) throw std::runtime_error("--port must be 1..65535");
            config.port = static_cast<unsigned short>(port);
        } else if (option == "--threads" || option == "--codec-threads") {
            const auto count = parse_unsigned(value, option.c_str());
            if (count > static_cast<unsigned>(std::numeric_limits<int>::max()))
                throw std::runtime_error("worker count is too large");
            if (option == "--threads") config.cpu_threads = static_cast<int>(count);
            else config.codec_threads = static_cast<int>(count);
        }
        else if (option == "--stream-frames") {
            const auto width = parse_unsigned(value, "--stream-frames");
            if (width != 1 && width != 2 && width != 4 && width != 8)
                throw std::runtime_error("--stream-frames must be 1, 2, 4, or 8");
            config.stream_frames = static_cast<int>(width);
        } else if (option == "--max-audio-queue-bytes") {
            const auto bytes = parse_unsigned(value, "--max-audio-queue-bytes");
            if (bytes < 64 * 1024 || bytes > 64 * 1024 * 1024)
                throw std::runtime_error("--max-audio-queue-bytes must be between 65536 and 67108864");
            config.max_queued_audio_bytes = bytes;
        } else if (option == "--websocket-idle-timeout-seconds") {
            const auto seconds = parse_unsigned(value, "--websocket-idle-timeout-seconds");
            if (seconds > 86400)
                throw std::runtime_error("--websocket-idle-timeout-seconds must be between 0 and 86400");
            config.websocket_idle_timeout_seconds = seconds;
        } else if (option == "--backend") {
            if (value == "cpu") config.runtime.backend = sura_server::Backend::cpu;
            else if (value == "blas") config.runtime.backend = sura_server::Backend::blas;
            else throw std::runtime_error("--backend must be cpu or blas");
        } else throw std::runtime_error("unknown option: " + option);
    }
    if (config.talker.empty() || config.codec.empty() || config.reference_wav.empty())
        throw std::runtime_error("--talker, --codec, and --persona-wav are required");
    if (config.persona_id.empty()) throw std::runtime_error("--persona-id must not be empty");
    return config;
}

} // namespace

int main(int argc, char ** argv) {
    try {
        auto config = parse_args(argc, argv);
        auto server = std::make_shared<sura_server::SharedServer>();
        server->persona_id = config.persona_id;
        server->max_queued_audio_bytes = config.max_queued_audio_bytes;
        server->websocket_idle_timeout_seconds = config.websocket_idle_timeout_seconds;
        try {
            server->reference_audio = sura_server::read_reference_wav(config.reference_wav);
            server->runtime.initialize(config.runtime, config.talker, config.codec,
                                       config.cpu_threads, config.stream_frames, config.codec_threads);
            server->ready = server->runtime.ready();
            if (!server->ready) server->startup_error = "native runtime did not become ready";
        } catch (const std::exception & exception) {
            (void) exception;
            server->startup_error = "configured model or reference audio is unavailable or invalid";
            std::cerr << "sura-server not_ready code=model_unavailable\n";
        }

        net::io_context ioc(2);
        const auto address = net::ip::make_address(config.bind_address);
        tcp::acceptor acceptor(ioc, {address, config.port});
        acceptor.non_blocking(true);
        auto work_guard = net::make_work_guard(ioc);
        std::vector<std::weak_ptr<sura_server::Session>> sessions;
        std::vector<std::thread> io_threads;
        io_threads.emplace_back([&ioc] { ioc.run(); });
        io_threads.emplace_back([&ioc] { ioc.run(); });
        std::signal(SIGINT, sura_server::request_stop);
        std::signal(SIGTERM, sura_server::request_stop);
        std::cerr << "sura-server " << (server->ready ? "ready" : "not_ready")
                  << " protocol=1 listen=" << address.to_string() << ':' << config.port
                  << " path=/v1/tts persona=" << config.persona_id << " backend="
                  << (config.runtime.backend == sura_server::Backend::blas ? "blas" : "cpu") << '\n';

        while (!sura_server::stop_requested) {
            beast::error_code ec;
            tcp::socket socket(ioc);
            acceptor.accept(socket, ec);
            if (ec == net::error::would_block || ec == net::error::try_again) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }
            if (ec) throw beast::system_error(ec);
            if (server->connections.load(std::memory_order_relaxed) >= sura_server::kMaxConnections) {
                socket.shutdown(tcp::socket::shutdown_both, ec);
                socket.close(ec);
                continue;
            }
            socket.set_option(net::socket_base::send_buffer_size(sura_server::kSocketSendBufferBytes), ec);
            if (ec) {
                socket.close(ec);
                continue;
            }
            server->connections.fetch_add(1, std::memory_order_relaxed);
            auto session = std::make_shared<sura_server::Session>(std::move(socket), server, ioc);
            sessions.push_back(session);
            session->start();
            if (sessions.size() > 128) {
                sessions.erase(std::remove_if(sessions.begin(), sessions.end(),
                    [](const auto & weak) { return weak.expired(); }), sessions.end());
            }
        }
        acceptor.close();
        for (auto & weak : sessions) if (auto session = weak.lock()) session->shutdown();
        while (server->connections.load(std::memory_order_relaxed) != 0 ||
               server->active_workers.load(std::memory_order_relaxed) != 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        work_guard.reset();
        ioc.stop();
        for (auto & thread : io_threads) thread.join();
        return 0;
    } catch (const std::exception & exception) {
        std::cerr << "sura-server startup error: " << exception.what() << '\n';
        return 2;
    }
}
