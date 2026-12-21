#pragma once

#include "protocol/audio_framing.hpp"
#include "server/state.hpp"
#include <boost/asio.hpp>
#include <boost/beast.hpp>
#include <boost/json.hpp>
#include <condition_variable>
#include <deque>

namespace sura_server {

namespace net = boost::asio;
namespace beast = boost::beast;
namespace websocket = beast::websocket;
namespace http = beast::http;
namespace json = boost::json;
using tcp = net::ip::tcp;

// Ordered input is shared between the strand and one blocking worker.
// Hold mutex for input, its byte counters and the end marker.
struct TurnWork {
    enum class DeliveryMode { dialogue, realtime };
    struct Input {
        enum class Kind { text, profile, silence } kind = Kind::text;
        std::string text;
        std::shared_ptr<const VoiceProfile> voice;
        std::string persona_id;
        std::string emotion_id;
        std::uint32_t duration_ms = 0;
        std::size_t control_bytes = 0;
    };
    explicit TurnWork(std::string value) : id(std::move(value)) {}
    std::string id;
    std::int64_t seed = -1;
    DeliveryMode delivery_mode = DeliveryMode::dialogue;
    std::shared_ptr<const VoiceProfile> voice;
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<Input> input;
    std::size_t input_bytes = 0;
    std::size_t input_control_bytes = 0;
    bool input_ended = false;
    std::atomic<bool> cancel{false};
    std::atomic<bool> output_backpressure{false};
};

json::object error_event(std::string code, std::string message, const std::string & turn_id = {});

// The strand owns the protocol core, outgoing queue and socket writes.
// The worker posts owned frames back to it after reserving byte capacity.
class Session : public std::enable_shared_from_this<Session> {
  public:
    Session(tcp::socket socket, std::shared_ptr<SharedServer> server, net::io_context & ioc)
        : ws_(std::move(socket)), strand_(net::make_strand(ioc)), debug_timer_(strand_),
          server_(std::move(server)), core_(server_->limits, server_->admission) {
        core_.set_service_state(server_->ready ? ServiceState::ready : ServiceState::loading);
        ws_.read_message_max(kMaxMessageBytes);
    }

    void start();
    void shutdown();

  private:
    void respond_http(http::status status, std::string body);
    void read();
    void handle_json(const std::string & body);
    void launch_worker(const std::shared_ptr<TurnWork> & task);
    void run_turn(const std::shared_ptr<TurnWork> & task);
    bool reserve_audio(std::size_t bytes);
    void release_audio(std::size_t bytes);
    void worker_finished(const std::shared_ptr<TurnWork> & task, int status, std::string failure);
    void maybe_finish_cancel();
    void drop_audio(const std::string & id);
    void enqueue_json(json::object event);
    void write();
    void write_debug_snapshot();
    std::string current_id() const {
        return current_ ? current_->id : std::string{};
    }
    void close();

    websocket::stream<tcp::socket> ws_;
    net::strand<net::io_context::executor_type> strand_;
    net::steady_timer debug_timer_;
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
    std::string debug_payload_;
    std::size_t debug_text_cursor_ = 0;
    bool writing_ = false;
    bool worker_done_ = false;
    bool cancel_waiting_ = false;
    bool connected_ = true;
    bool closed_ = false;
    bool debug_subscriber_ = false;
    bool debug_writing_ = false;
    std::thread worker_thread_;
};

} // namespace sura_server
