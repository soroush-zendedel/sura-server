// Implements transport-independent turn validation, bounded queues, and inference admission.
#include "sura-server/protocol_core.hpp"

#include <atomic>
#include <stdexcept>
#include <utility>

namespace sura_server {
namespace {

std::uint64_t next_admission_owner() noexcept {
    static std::atomic<std::uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

} // namespace

bool InferenceAdmission::try_acquire(std::uint64_t owner) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (owner_ != 0 || maintenance_ || owner == 0)
        return false;
    owner_ = owner;
    return true;
}

void InferenceAdmission::release(std::uint64_t owner) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    if (owner_ == owner)
        owner_ = 0;
}

bool InferenceAdmission::try_acquire_maintenance() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (owner_ != 0 || maintenance_)
        return false;
    maintenance_ = true;
    return true;
}

void InferenceAdmission::release_maintenance() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    maintenance_ = false;
}

ProtocolCore::ProtocolCore(CoreLimits limits, std::shared_ptr<InferenceAdmission> admission)
    : limits_(limits), admission_(admission ? std::move(admission) : std::make_shared<InferenceAdmission>()),
      admission_owner_(next_admission_owner()) {
    if (limits_.max_turn_id_bytes == 0 || limits_.max_text_chunk_bytes == 0 ||
        limits_.max_pending_text_bytes == 0 || limits_.max_turn_text_bytes == 0 ||
        limits_.max_turns_per_session == 0 || limits_.max_pending_text_bytes > limits_.max_turn_text_bytes) {
        throw std::invalid_argument(
            "protocol core limits must be positive and pending text must fit the turn limit");
    }
}

CoreStatus ProtocolCore::start(const std::string & turn_id) {
    if (service_state_ != ServiceState::ready)
        return CoreStatus::not_ready;
    if (turn_id.empty() || turn_id.size() > limits_.max_turn_id_bytes)
        return CoreStatus::invalid;
    if (used_turn_ids_.count(turn_id) != 0)
        return CoreStatus::duplicate_turn;
    if (used_turn_ids_.size() >= limits_.max_turns_per_session)
        return CoreStatus::limit_exceeded;
    if (active_turn_ || !admission_->try_acquire(admission_owner_))
        return CoreStatus::busy;

    try {
        used_turn_ids_.insert(turn_id);
        turns_.emplace(turn_id, Turn{});
    } catch (...) {
        used_turn_ids_.erase(turn_id);
        admission_->release(admission_owner_);
        throw;
    }
    active_turn_ = turn_id;
    return CoreStatus::accepted;
}

CoreStatus ProtocolCore::validate_active(const std::string & turn_id, Turn *& turn) {
    const auto it = turns_.find(turn_id);
    if (it == turns_.end())
        return CoreStatus::unknown_turn;
    if (!active_turn_ || *active_turn_ != turn_id)
        return CoreStatus::turn_closed;
    turn = &it->second;
    return CoreStatus::accepted;
}

CoreStatus ProtocolCore::append_text(const std::string & turn_id, const std::string & text) {
    Turn *turn = nullptr;
    const auto status = validate_active(turn_id, turn);
    if (status != CoreStatus::accepted)
        return status;
    if (turn->state != TurnState::active)
        return CoreStatus::turn_closed;
    if (text.empty())
        return CoreStatus::invalid;
    if (text.size() > limits_.max_text_chunk_bytes ||
        text.size() > limits_.max_turn_text_bytes - turn->total_bytes ||
        text.size() > limits_.max_pending_text_bytes - turn->queued_bytes) {
        return CoreStatus::limit_exceeded;
    }
    turn->text.push_back(text);
    turn->queued_bytes += text.size();
    turn->total_bytes += text.size();
    pending_text_bytes_ += text.size();
    return CoreStatus::accepted;
}

CoreStatus ProtocolCore::end_input(const std::string & turn_id) {
    Turn *turn = nullptr;
    const auto status = validate_active(turn_id, turn);
    if (status != CoreStatus::accepted)
        return status;
    if (turn->state != TurnState::active)
        return CoreStatus::turn_closed;
    turn->state = TurnState::input_ended;
    return CoreStatus::accepted;
}

CoreStatus ProtocolCore::request_cancel(const std::string & turn_id) {
    Turn *turn = nullptr;
    const auto status = validate_active(turn_id, turn);
    if (status != CoreStatus::accepted)
        return status;
    if (turn->state != TurnState::active && turn->state != TurnState::input_ended) {
        return CoreStatus::turn_closed;
    }
    pending_text_bytes_ -= turn->queued_bytes;
    turn->queued_bytes = 0;
    turn->text.clear();
    turn->state = TurnState::cancel_pending;
    return CoreStatus::accepted;
}

CoreStatus ProtocolCore::acknowledge_cancel_after_output_fence(const std::string & turn_id) {
    Turn *turn = nullptr;
    const auto status = validate_active(turn_id, turn);
    if (status != CoreStatus::accepted)
        return status;
    if (turn->state != TurnState::cancel_pending)
        return CoreStatus::invalid_state;
    turn->state = TurnState::cancelled;
    active_turn_.reset();
    release_admission();
    return CoreStatus::accepted;
}

CoreStatus ProtocolCore::complete(const std::string & turn_id) {
    Turn *turn = nullptr;
    const auto status = validate_active(turn_id, turn);
    if (status != CoreStatus::accepted)
        return status;
    if (turn->state != TurnState::input_ended || turn->queued_bytes != 0) {
        return CoreStatus::invalid_state;
    }
    turn->state = TurnState::completed;
    active_turn_.reset();
    release_admission();
    return CoreStatus::accepted;
}

CoreStatus ProtocolCore::fail(const std::string & turn_id) {
    Turn *turn = nullptr;
    const auto status = validate_active(turn_id, turn);
    if (status != CoreStatus::accepted)
        return status;
    pending_text_bytes_ -= turn->queued_bytes;
    turn->queued_bytes = 0;
    turn->text.clear();
    turn->state = TurnState::failed;
    active_turn_.reset();
    release_admission();
    return CoreStatus::accepted;
}

std::optional<std::string> ProtocolCore::take_text(const std::string & turn_id) {
    const auto it = turns_.find(turn_id);
    if (it == turns_.end() || !active_turn_ || *active_turn_ != turn_id || it->second.text.empty()) {
        return std::nullopt;
    }
    auto text = std::move(it->second.text.front());
    it->second.text.pop_front();
    const auto bytes = text.size();
    it->second.queued_bytes -= bytes;
    pending_text_bytes_ -= bytes;
    return text;
}

std::optional<TurnState> ProtocolCore::turn_state(const std::string & turn_id) const {
    const auto it = turns_.find(turn_id);
    if (it == turns_.end())
        return std::nullopt;
    return it->second.state;
}

std::optional<std::string> ProtocolCore::active_turn_id() const {
    return active_turn_;
}

void ProtocolCore::release_admission() noexcept {
    admission_->release(admission_owner_);
}

const char *to_string(CoreStatus status) noexcept {
    switch (status) {
        case CoreStatus::accepted:
            return "accepted";
        case CoreStatus::not_ready:
            return "not_ready";
        case CoreStatus::invalid:
            return "invalid";
        case CoreStatus::duplicate_turn:
            return "duplicate_turn";
        case CoreStatus::busy:
            return "busy";
        case CoreStatus::unknown_turn:
            return "unknown_turn";
        case CoreStatus::turn_closed:
            return "turn_closed";
        case CoreStatus::limit_exceeded:
            return "limit_exceeded";
        case CoreStatus::invalid_state:
            return "invalid_state";
    }
    return "unknown";
}

const char *to_string(TurnState state) noexcept {
    switch (state) {
        case TurnState::active:
            return "active";
        case TurnState::input_ended:
            return "input_ended";
        case TurnState::cancel_pending:
            return "cancel_pending";
        case TurnState::cancelled:
            return "cancelled";
        case TurnState::completed:
            return "completed";
        case TurnState::failed:
            return "failed";
    }
    return "unknown";
}

} // namespace sura_server
