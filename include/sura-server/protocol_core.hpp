#pragma once

// Public transport-independent state types for bounded turns and shared inference admission.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace sura_server {

enum class ServiceState { loading, ready, stopping };
enum class TurnState { active, input_ended, cancel_pending, cancelled, completed, failed };
enum class CoreStatus {
    accepted,
    not_ready,
    invalid,
    duplicate_turn,
    busy,
    unknown_turn,
    turn_closed,
    limit_exceeded,
    invalid_state,
};

struct CoreLimits {
    std::size_t max_turn_id_bytes = 128;
    std::size_t max_text_chunk_bytes = 16 * 1024;
    std::size_t max_pending_text_bytes = 64 * 1024;
    std::size_t max_turn_text_bytes = 1024 * 1024;
    std::size_t max_turns_per_session = 1024;
};

// Share one gate among connection cores to enforce one active inference turn
// per resident model context. The lock protects admission across event loops.
class InferenceAdmission {
  public:
    bool try_acquire(std::uint64_t owner);
    void release(std::uint64_t owner) noexcept;
    bool try_acquire_maintenance();
    void release_maintenance() noexcept;

  private:
    std::mutex mutex_;
    std::uint64_t owner_ = 0;
    bool maintenance_ = false;
};

// Transport-independent control/state core. WebSocket parsing, persona
// lookup, inference, and binary audio framing are intentionally outside it.
class ProtocolCore {
  public:
    explicit ProtocolCore(CoreLimits limits = {}, std::shared_ptr<InferenceAdmission> admission = {});

    void set_service_state(ServiceState state) noexcept {
        service_state_ = state;
    }
    ServiceState service_state() const noexcept {
        return service_state_;
    }

    CoreStatus start(const std::string & turn_id);
    CoreStatus append_text(const std::string & turn_id, const std::string & text);
    CoreStatus end_input(const std::string & turn_id);
    CoreStatus request_cancel(const std::string & turn_id);

    // The transport/inference adapter calls this only after queued and
    // in-flight audio for the turn has been fenced and can no longer be sent.
    CoreStatus acknowledge_cancel_after_output_fence(const std::string & turn_id);
    CoreStatus complete(const std::string & turn_id);
    CoreStatus fail(const std::string & turn_id);

    std::optional<std::string> take_text(const std::string & turn_id);
    std::optional<TurnState> turn_state(const std::string & turn_id) const;
    std::optional<std::string> active_turn_id() const;
    std::size_t pending_text_bytes() const noexcept {
        return pending_text_bytes_;
    }

  private:
    struct Turn {
        TurnState state = TurnState::active;
        std::deque<std::string> text;
        std::size_t queued_bytes = 0;
        std::size_t total_bytes = 0;
    };

    CoreStatus validate_active(const std::string & turn_id, Turn *& turn);
    void release_admission() noexcept;
    CoreLimits limits_;
    std::shared_ptr<InferenceAdmission> admission_;
    std::uint64_t admission_owner_;
    ServiceState service_state_ = ServiceState::loading;
    std::unordered_set<std::string> used_turn_ids_;
    std::unordered_map<std::string, Turn> turns_;
    std::optional<std::string> active_turn_;
    std::size_t pending_text_bytes_ = 0;
};

const char *to_string(CoreStatus status) noexcept;
const char *to_string(TurnState state) noexcept;

} // namespace sura_server
