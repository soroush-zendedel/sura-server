#include "server/debug.hpp"
#include "server/documents.hpp"
#include "server/session.hpp"
#include <stdexcept>

namespace sura_server {

namespace {
bool authorized_request(const http::request<http::string_body> & request, const std::string & api_key) {
    if (api_key.empty())
        return false;
    const auto value = request[http::field::authorization];
    const std::string expected = "Bearer " + api_key;
    if (value.size() != expected.size())
        return false;
    unsigned char difference = 0;
    for (std::size_t i = 0; i < expected.size(); ++i)
        difference |= static_cast<unsigned char>(value[i] ^ expected[i]);
    return difference == 0;
}

} // namespace

void Session::start() {
    auto self = shared_from_this();
    http::async_read(
        ws_.next_layer(), http_buffer_, request_,
        net::bind_executor(strand_, [self](beast::error_code ec, std::size_t) {
            if (ec)
                return self->close();
            const auto target = self->request_.target();
            if (target == "/v1/debug") {
                if (self->request_[http::field::sec_websocket_protocol] != kDebugSubprotocol) {
                    self->respond_http(http::status::bad_request,
                                       "{\"error\":\"expected WebSocket subprotocol sura.debug.v1\"}");
                    return;
                }
                websocket::stream_base::timeout timeouts;
                timeouts.handshake_timeout = std::chrono::seconds(30);
                timeouts.idle_timeout = std::chrono::seconds(self->server_->websocket_idle_timeout_seconds);
                timeouts.keep_alive_pings = true;
                self->ws_.set_option(timeouts);
                self->ws_.set_option(
                    websocket::stream_base::decorator([](websocket::response_type & response) {
                        response.set(http::field::sec_websocket_protocol, kDebugSubprotocol);
                        response.set(http::field::server, "sura-server");
                    }));
                self->ws_.async_accept(self->request_,
                                       net::bind_executor(self->strand_, [self](beast::error_code accept_ec) {
                                           if (accept_ec)
                                               return self->close();
                                           self->debug_subscriber_ = true;
                                           debug_add_observer(*self->server_);
                                           self->read();
                                           self->write_debug_snapshot();
                                       }));
                return;
            }
            if (target == "/v1/cache/refresh") {
                if (!authorized_request(self->request_, self->server_->api_key)) {
                    self->respond_http(http::status::unauthorized,
                                       json::serialize(json::object{{"error", "unauthorized"}}));
                } else if (self->request_.method() != http::verb::post) {
                    self->respond_http(http::status::method_not_allowed,
                                       json::serialize(json::object{{"error", "method_not_allowed"}}));
                } else if (!self->request_.body().empty()) {
                    self->respond_http(http::status::bad_request,
                                       json::serialize(json::object{{"error", "body_not_allowed"}}));
                } else if (!self->server_->ready) {
                    self->respond_http(http::status::service_unavailable,
                                       json::serialize(json::object{{"error", "model_unavailable"}}));
                } else {
                    std::string job_id;
                    if (!start_cache_refresh(*self->server_, job_id)) {
                        self->respond_http(
                            http::status::conflict,
                            json::serialize(json::object{
                                {"error", "busy"}, {"message", "inference or cache refresh is active"}}));
                    } else {
                        self->respond_http(http::status::accepted, json::serialize(json::object{
                                                                       {"type", "cache_refresh"},
                                                                       {"job_id", job_id},
                                                                       {"state", "running"},
                                                                       {"status_path", "/v1/cache/status"}}));
                    }
                }
                return;
            }
            if (target == "/v1/admin/restart") {
                if (!authorized_request(self->request_, self->server_->api_key)) {
                    self->respond_http(http::status::unauthorized,
                                       json::serialize(json::object{{"error", "unauthorized"}}));
                } else if (self->request_.method() != http::verb::post) {
                    self->respond_http(http::status::method_not_allowed,
                                       json::serialize(json::object{{"error", "method_not_allowed"}}));
                } else if (!self->request_.body().empty()) {
                    self->respond_http(http::status::bad_request,
                                       json::serialize(json::object{{"error", "body_not_allowed"}}));
                } else if (self->server_->cache_refreshing.load(std::memory_order_relaxed) ||
                           !self->server_->admission->try_acquire_maintenance()) {
                    self->respond_http(
                        http::status::conflict,
                        json::serialize(json::object{
                            {"error", "busy"},
                            {"message", "restart refused while inference or cache maintenance is active"}}));
                } else {
                    self->server_->restart_pending.store(true, std::memory_order_relaxed);
                    self->respond_http(
                        http::status::accepted,
                        json::serialize(
                            json::object{{"type", "restart"},
                                         {"state", "accepted"},
                                         {"message", "server will restart with its current configuration"}}));
                    restart_requested.store(true, std::memory_order_relaxed);
                }
                return;
            }
            if (target == "/v1/settings") {
                if (self->request_.method() == http::verb::get) {
                    self->respond_http(
                        http::status::ok,
                        json::serialize(json::object{
                            {"backend", self->server_->backend},
                            {"blas_vendor", SURA_SERVER_BLAS_VENDOR},
                            {"available_backends",
                             SURA_SERVER_HAS_BLAS ? json::array{"cpu", "blas"} : json::array{"cpu"}},
                            {"execution_mode", self->server_->execution_mode},
                            {"talker", self->server_->talker_path},
                            {"codec", self->server_->codec_path},
                            {"models_dir", self->server_->models_search_directory},
                            {"personas_dir", self->server_->personas_directory},
                            {"cache_dir", self->server_->cache_dir},
                            {"persona_wav", self->server_->reference_wav_override},
                            {"persona_id", self->server_->default_persona_id},
                            {"host", self->server_->listen_host},
                            {"port", self->server_->listen_port},
                            {"reference_conditioning",
                             self->server_->reference_conditioning == "icl" ? "icl" : "speaker-only"},
                            {"talker_threads", self->server_->talker_threads},
                            {"codec_threads", self->server_->codec_threads},
                            {"stream_frames", self->server_->stream_frames},
                            {"max_audio_queue_bytes", self->server_->max_queued_audio_bytes},
                            {"websocket_idle_timeout_seconds", self->server_->websocket_idle_timeout_seconds},
                            {"restart_required", false}}));
                } else if (self->request_.method() != http::verb::put) {
                    self->respond_http(http::status::method_not_allowed,
                                       json::serialize(json::object{{"error", "method_not_allowed"}}));
                } else if (!authorized_request(self->request_, self->server_->api_key)) {
                    self->respond_http(http::status::unauthorized,
                                       json::serialize(json::object{{"error", "unauthorized"}}));
                } else {
                    try {
                        beast::error_code parse_error;
                        auto body = json::parse(self->request_.body(), parse_error);
                        if (parse_error || !body.is_object())
                            throw std::invalid_argument("expected JSON object");
                        std::map<std::string, std::string> updates;
                        const auto & values = body.as_object();
                        if (const auto it = values.find("backend"); it != values.end()) {
                            if (!it->value().is_string())
                                throw std::invalid_argument("backend must be a string");
                            const std::string v(it->value().as_string());
                            if (v != "cpu" && v != "blas")
                                throw std::invalid_argument("backend must be cpu or blas");
                            if (v == "blas" && !SURA_SERVER_HAS_BLAS)
                                throw std::invalid_argument("this server build has no BLAS backend");
                            updates["SURA_BACKEND"] = v;
                        }
                        if (const auto it = values.find("execution_mode"); it != values.end()) {
                            if (!it->value().is_string())
                                throw std::invalid_argument("execution_mode must be a string");
                            const std::string v(it->value().as_string());
                            if (v != "overlap" && v != "serialized")
                                throw std::invalid_argument("execution_mode must be overlap or serialized");
                            updates["SURA_EXECUTION_MODE"] = v;
                        }
                        const std::pair<const char *, const char *> string_settings[] = {
                            {"talker", "SURA_TALKER"},         {"codec", "SURA_CODEC"},
                            {"models_dir", "SURA_MODELS_DIR"}, {"personas_dir", "SURA_PERSONAS_DIR"},
                            {"cache_dir", "SURA_CACHE_DIR"},   {"persona_wav", "SURA_PERSONA_WAV"},
                            {"persona_id", "SURA_PERSONA_ID"}};
                        for (const auto & [name, env] : string_settings) {
                            const auto it = values.find(name);
                            if (it == values.end())
                                continue;
                            if (!it->value().is_string())
                                throw std::invalid_argument(std::string(name) + " must be a string");
                            const std::string v(it->value().as_string());
                            const bool optional = std::string(name) == "persona_wav";
                            if ((!optional && v.empty()) || v.size() > 4096 ||
                                v.find_first_of("\r\n=") != std::string::npos)
                                throw std::invalid_argument(
                                    std::string(name) + " must be nonempty and contain no newline or '='");
                            updates[env] = v;
                        }
                        if (const auto it = values.find("host"); it != values.end()) {
                            if (!it->value().is_string())
                                throw std::invalid_argument("host must be a string");
                            const std::string host(it->value().as_string());
                            (void)net::ip::make_address(host);
                            updates["SURA_HOST"] = host;
                        }
                        if (const auto it = values.find("reference_conditioning"); it != values.end()) {
                            if (!it->value().is_string())
                                throw std::invalid_argument("reference_conditioning must be a string");
                            const std::string v(it->value().as_string());
                            if (v != "speaker-only" && v != "icl")
                                throw std::invalid_argument(
                                    "reference_conditioning must be speaker-only or icl");
                            updates["SURA_REFERENCE_CONDITIONING"] = v;
                        }
                        auto integer = [&](const char *name, const char *env, int maximum) {
                            const auto it = values.find(name);
                            if (it == values.end())
                                return;
                            if (!it->value().is_int64())
                                throw std::invalid_argument(std::string(name) + " must be an integer");
                            const auto v = it->value().as_int64();
                            if (v < 0 || v > maximum)
                                throw std::invalid_argument(std::string(name) + " is out of range");
                            updates[env] = std::to_string(v);
                        };
                        integer("talker_threads", "SURA_THREADS", 256);
                        integer("codec_threads", "SURA_CODEC_THREADS", 256);
                        integer("stream_frames", "SURA_STREAM_FRAMES", 8);
                        integer("max_audio_queue_bytes", "SURA_MAX_AUDIO_QUEUE_BYTES", 64 * 1024 * 1024);
                        integer("websocket_idle_timeout_seconds", "SURA_WEBSOCKET_IDLE_TIMEOUT_SECONDS",
                                86400);
                        integer("port", "SURA_PORT", 65535);
                        if (updates.count("SURA_PORT") && updates["SURA_PORT"] == "0")
                            throw std::invalid_argument("port must be 1..65535");
                        if (updates.empty())
                            throw std::invalid_argument("no supported settings supplied");
                        if (updates.count("SURA_STREAM_FRAMES") && updates["SURA_STREAM_FRAMES"] != "1" &&
                            updates["SURA_STREAM_FRAMES"] != "2" && updates["SURA_STREAM_FRAMES"] != "4" &&
                            updates["SURA_STREAM_FRAMES"] != "8")
                            throw std::invalid_argument("stream_frames must be 1, 2, 4, or 8");
                        if (updates.count("SURA_MAX_AUDIO_QUEUE_BYTES") &&
                            std::stoul(updates["SURA_MAX_AUDIO_QUEUE_BYTES"]) < 65536)
                            throw std::invalid_argument("max_audio_queue_bytes must be at least 65536");
                        if (self->server_->cache_refreshing.load() ||
                            !self->server_->admission->try_acquire_maintenance()) {
                            self->respond_http(http::status::conflict,
                                               json::serialize(json::object{{"error", "busy"}}));
                        } else {
                            persist_runtime_settings(updates);
                            self->server_->restart_pending.store(true);
                            {
                                std::lock_guard<std::mutex> lock(restart_args_mutex);
                                restart_args.clear();
                                for (const auto & [key, value] : updates) {
                                    const char *option =
                                        key == "SURA_BACKEND"                  ? "--backend"
                                        : key == "SURA_EXECUTION_MODE"         ? "--execution-mode"
                                        : key == "SURA_TALKER"                 ? "--talker"
                                        : key == "SURA_CODEC"                  ? "--codec"
                                        : key == "SURA_MODELS_DIR"             ? "--models-dir"
                                        : key == "SURA_PERSONAS_DIR"           ? "--personas-dir"
                                        : key == "SURA_CACHE_DIR"              ? "--cache-dir"
                                        : key == "SURA_PERSONA_WAV"            ? "--persona-wav"
                                        : key == "SURA_PERSONA_ID"             ? "--persona-id"
                                        : key == "SURA_HOST"                   ? "--host"
                                        : key == "SURA_PORT"                   ? "--port"
                                        : key == "SURA_REFERENCE_CONDITIONING" ? "--reference-conditioning"
                                        : key == "SURA_MAX_AUDIO_QUEUE_BYTES"  ? "--max-audio-queue-bytes"
                                        : key == "SURA_WEBSOCKET_IDLE_TIMEOUT_SECONDS"
                                            ? "--websocket-idle-timeout-seconds"
                                        : key == "SURA_THREADS"       ? "--threads"
                                        : key == "SURA_CODEC_THREADS" ? "--codec-threads"
                                                                      : "--stream-frames";
                                    restart_args.emplace_back(option);
                                    restart_args.push_back(value);
                                }
                            }
                            self->respond_http(
                                http::status::accepted,
                                json::serialize(
                                    json::object{{"type", "settings_update"},
                                                 {"state", "restart_pending"},
                                                 {"settings", body},
                                                 {"message", "settings saved to .env; server restarting"}}));
                            restart_requested.store(true);
                        }
                    } catch (const std::exception & error) {
                        self->respond_http(http::status::bad_request,
                                           json::serialize(json::object{{"error", error.what()}}));
                    }
                }
                return;
            }
            if (target == "/v1/cache/status") {
                if (self->request_.method() != http::verb::get) {
                    self->respond_http(http::status::method_not_allowed,
                                       json::serialize(json::object{{"error", "method_not_allowed"}}));
                } else {
                    self->respond_http(http::status::ok,
                                       json::serialize(cache_status_document(*self->server_)));
                }
                return;
            }
            if (target == "/" || target == "/health/live" || target == "/health/ready" ||
                target == "/v1/info" || target == "/v1/catalog" || target == "/v1/models") {
                if (self->request_.method() != http::verb::get) {
                    self->respond_http(http::status::method_not_allowed,
                                       json::serialize(json::object{{"error", "method_not_allowed"}}));
                } else if (target == "/") {
                    self->respond_http(http::status::ok, json::serialize(discovery_document(*self->server_)));
                } else if (target == "/health/live") {
                    self->respond_http(
                        http::status::ok,
                        json::serialize(json::object{{"status", "alive"}, {"service", "sura-server"}}));
                } else if (target == "/health/ready") {
                    const auto status =
                        self->server_->ready ? http::status::ok : http::status::service_unavailable;
                    self->respond_http(
                        status, json::serialize(json::object{
                                    {"status", self->server_->ready ? "ready" : "not_ready"},
                                    {"reason_code", self->server_->ready ? "ready" : "model_unavailable"}}));
                } else if (target == "/v1/info") {
                    self->respond_http(http::status::ok, json::serialize(info_document(*self->server_)));
                } else if (target == "/v1/models") {
                    self->respond_http(http::status::ok, json::serialize(models_document(*self->server_)));
                } else {
                    self->respond_http(http::status::ok, json::serialize(catalog_document(*self->server_)));
                }
                return;
            }
            if (self->request_.target() != "/v1/tts") {
                self->respond_http(http::status::not_found, "{\"error\":\"not_found\"}");
                return;
            }
            if (self->request_[http::field::sec_websocket_protocol] != kSubprotocol) {
                self->respond_http(
                    http::status::bad_request,
                    "{\"error\":\"expected WebSocket path /v1/tts and subprotocol sura.tts.v1\"}");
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
            self->ws_.async_accept(
                self->request_, net::bind_executor(self->strand_, [self](beast::error_code accept_ec) {
                    if (accept_ec)
                        return self->close();
                    if (self->server_->ready) {
                        self->enqueue_json(json::object{{"type", "ready"},
                                                        {"protocol_version", 1},
                                                        {"sample_rate", 24000},
                                                        {"channels", 1},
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

void Session::respond_http(http::status status, std::string body) {
    rejection_.version(11);
    rejection_.result(status);
    rejection_.set(http::field::content_type, "application/json; charset=utf-8");
    rejection_.set(http::field::cache_control, "no-store");
    rejection_.set(http::field::server, "sura-server");
    rejection_.keep_alive(false);
    rejection_.body() = std::move(body);
    rejection_.prepare_payload();
    auto self = shared_from_this();
    http::async_write(ws_.next_layer(), rejection_,
                      net::bind_executor(strand_, [self](beast::error_code, std::size_t) { self->close(); }));
}

} // namespace sura_server
