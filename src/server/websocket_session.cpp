#include "server/debug.hpp"
#include "server/session.hpp"
#include <iostream>

namespace sura_server {

void Session::shutdown() {
    auto self = shared_from_this();
    net::post(strand_, [self] {
        self->connected_ = false;
        self->close();
    });
}

void Session::read() {
    auto self = shared_from_this();
    ws_.async_read(read_buffer_, net::bind_executor(strand_, [self](beast::error_code ec, std::size_t) {
                       if (ec) {
                           self->connected_ = false;
                           if (self->current_)
                               self->current_->cancel.store(true, std::memory_order_relaxed);
                           self->close();
                           return;
                       }
                       const bool is_text = self->ws_.got_text();
                       const auto body = beast::buffers_to_string(self->read_buffer_.data());
                       self->read_buffer_.consume(self->read_buffer_.size());
                       if (self->debug_subscriber_) {
                           if (!is_text || body == "unsubscribe")
                               return self->close();
                       } else if (!is_text) {
                           self->enqueue_json(
                               error_event("invalid_message", "control messages must be JSON text"));
                       } else {
                           self->handle_json(body);
                       }
                       self->read();
                   }));
}

bool Session::reserve_audio(std::size_t bytes) {
    auto current = queued_audio_bytes_.load(std::memory_order_relaxed);
    while (current + bytes <= server_->max_queued_audio_bytes) {
        if (queued_audio_bytes_.compare_exchange_weak(current, current + bytes, std::memory_order_relaxed))
            return true;
    }
    return false;
}

void Session::release_audio(std::size_t bytes) {
    queued_audio_bytes_.fetch_sub(bytes, std::memory_order_relaxed);
}

void Session::worker_finished(const std::shared_ptr<TurnWork> & task, int status, std::string failure) {
    if (current_ != task)
        return;
    if (worker_thread_.joinable())
        worker_thread_.join();
    server_->active_workers.fetch_sub(1, std::memory_order_relaxed);
    worker_done_ = true;
    if (!connected_) {
        core_.fail(task->id);
        debug_finish_turn(*server_, task->id, "disconnected");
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
        debug_finish_turn(*server_, task->id, "failed");
        std::cerr << "sura-server output_backpressure limit_bytes=" << server_->max_queued_audio_bytes
                  << '\n';
        enqueue_json(error_event("output_backpressure", "audio output queue limit exceeded", task->id));
        current_.reset();
        return;
    }
    if (status != 0) {
        drop_audio(task->id);
        core_.fail(task->id);
        debug_finish_turn(*server_, task->id, "failed");
        enqueue_json(
            error_event("inference_failed", failure.empty() ? "native synthesis failed" : failure, task->id));
        current_.reset();
        return;
    }
    if (core_.complete(task->id) != CoreStatus::accepted) {
        core_.fail(task->id);
        debug_finish_turn(*server_, task->id, "failed");
        enqueue_json(error_event("internal_state", "turn could not be completed", task->id));
    } else {
        debug_finish_turn(*server_, task->id, "completed");
        enqueue_json(json::object{{"type", "turn_complete"}, {"turn_id", task->id}});
    }
    current_.reset();
}

void Session::maybe_finish_cancel() {
    if (!cancel_waiting_ || !worker_done_ || !current_)
        return;
    drop_audio(current_->id);
    if (writing_turn_ == current_->id)
        return;
    const auto id = current_->id;
    const auto result = core_.acknowledge_cancel_after_output_fence(id);
    debug_finish_turn(*server_, id, result == CoreStatus::accepted ? "cancelled" : "failed");
    if (result == CoreStatus::accepted)
        enqueue_json(json::object{{"type", "cancelled"}, {"turn_id", id}});
    else
        enqueue_json(error_event("cancel_failed", "output fence could not be confirmed", id));
    current_.reset();
    cancel_waiting_ = false;
    worker_done_ = false;
}

void Session::drop_audio(const std::string & id) {
    auto it = outgoing_.begin();
    if (writing_ && it != outgoing_.end())
        ++it;
    for (; it != outgoing_.end();) {
        if (it->binary && it->turn_id == id) {
            release_audio(it->audio_bytes);
            it = outgoing_.erase(it);
        } else
            ++it;
    }
}

void Session::enqueue_json(json::object event) {
    const auto text = json::serialize(event);
    auto current = queued_control_bytes_.load(std::memory_order_relaxed);
    while (current + text.size() <= kMaxQueuedControlBytes) {
        if (queued_control_bytes_.compare_exchange_weak(current, current + text.size(),
                                                        std::memory_order_relaxed))
            break;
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

void Session::write() {
    if (writing_ || outgoing_.empty() || !connected_)
        return;
    writing_ = true;
    writing_turn_ = outgoing_.front().binary ? outgoing_.front().turn_id : std::string{};
    ws_.binary(outgoing_.front().binary);
    auto self = shared_from_this();
    ws_.async_write(net::buffer(outgoing_.front().payload),
                    net::bind_executor(strand_, [self](beast::error_code ec, std::size_t) {
                        const auto completed_turn = self->writing_turn_;
                        if (!self->outgoing_.empty() && self->outgoing_.front().binary)
                            self->release_audio(self->outgoing_.front().audio_bytes);
                        else if (!self->outgoing_.empty())
                            self->queued_control_bytes_.fetch_sub(self->outgoing_.front().control_bytes,
                                                                  std::memory_order_relaxed);
                        if (!self->outgoing_.empty())
                            self->outgoing_.pop_front();
                        self->writing_ = false;
                        self->writing_turn_.clear();
                        if (ec) {
                            self->connected_ = false;
                            if (self->current_)
                                self->current_->cancel.store(true, std::memory_order_relaxed);
                            self->close();
                            return;
                        }
                        if (self->cancel_waiting_ && completed_turn == self->current_id())
                            self->maybe_finish_cancel();
                        self->write();
                    }));
}

void Session::write_debug_snapshot() {
    if (!connected_ || closed_ || !debug_subscriber_ || debug_writing_)
        return;
    debug_payload_ = json::serialize(debug_snapshot(*server_, debug_text_cursor_));
    debug_writing_ = true;
    ws_.text(true);
    auto self = shared_from_this();
    ws_.async_write(net::buffer(debug_payload_),
                    net::bind_executor(strand_, [self](beast::error_code ec, std::size_t) {
                        self->debug_writing_ = false;
                        if (ec) {
                            self->connected_ = false;
                            self->close();
                            return;
                        }
                        self->debug_timer_.expires_after(std::chrono::milliseconds(250));
                        self->debug_timer_.async_wait(
                            net::bind_executor(self->strand_, [self](beast::error_code timer_ec) {
                                if (!timer_ec)
                                    self->write_debug_snapshot();
                            }));
                    }));
}

void Session::close() {
    if (closed_)
        return;
    closed_ = true;
    connected_ = false;
    beast::error_code timer_ec;
    debug_timer_.cancel(timer_ec);
    if (debug_subscriber_) {
        debug_subscriber_ = false;
        debug_remove_observer(*server_);
    }
    if (current_)
        current_->cancel.store(true, std::memory_order_relaxed);
    if (current_) {
        std::lock_guard<std::mutex> lock(current_->mutex);
        current_->cv.notify_all();
    }
    server_->connections.fetch_sub(1, std::memory_order_relaxed);
    beast::error_code ignored;
    ws_.next_layer().shutdown(tcp::socket::shutdown_both, ignored);
    ws_.next_layer().close(ignored);
}

} // namespace sura_server
