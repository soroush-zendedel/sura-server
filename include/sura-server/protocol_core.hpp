#pragma once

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

/// Readiness checked when admitting a new turn.
enum class ServiceState { loading, ready, stopping };
/// Lifecycle of one connection-scoped turn ID.
enum class TurnState { active, input_ended, cancel_pending, cancelled, completed, failed };
/// Validation or transition result returned to the transport.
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

/// Positive byte and count limits checked at construction.
struct CoreLimits {
    /// Maximum encoded turn identifier size.
    std::size_t max_turn_id_bytes = 128;
    /// Maximum bytes accepted by one append.
    std::size_t max_text_chunk_bytes = 16 * 1024;
    /// Maximum unread payload, bounded by the lifetime text budget.
    std::size_t max_pending_text_bytes = 64 * 1024;
    /// Cumulative text budget, including already consumed chunks.
    std::size_t max_turn_text_bytes = 1024 * 1024;
    /// Maximum unique accepted IDs retained by this session.
    std::size_t max_turns_per_session = 1024;
};

/// Mutex-protected gate shared across sessions using the same model context.
class InferenceAdmission {
  public:
    /// Reserve the idle context for a nonzero owner without waiting for another turn.
    bool try_acquire(std::uint64_t owner);
    /// Release only if the owner matches.
    void release(std::uint64_t owner) noexcept;
    /// Exclude inference for a cache refresh when the context is idle.
    bool try_acquire_maintenance();
    /// End an acquired maintenance interval, including on failure.
    void release_maintenance() noexcept;

  private:
    std::mutex mutex_;
    std::uint64_t owner_ = 0;
    bool maintenance_ = false;
};

/// One connection’s protocol state. Serialize all access on the session strand.
/// Share the admission gate across connections. Finish or fail an admitted turn before destroying
/// the core, including after disconnect. Do not copy active state.
class ProtocolCore {
  public:
    /// Create a loading session. Omitting admission creates an independent gate.
    /// @throws std::invalid_argument for zero limits or a pending budget larger than the turn budget.
    explicit ProtocolCore(CoreLimits limits = {}, std::shared_ptr<InferenceAdmission> admission = {});

    /// Change admission readiness without terminating an existing turn.
    void set_service_state(ServiceState state) noexcept {
        service_state_ = state;
    }
    /// Return the current admission readiness.
    ServiceState service_state() const noexcept {
        return service_state_;
    }

    /// Reserve inference and remember the ID for this connection on success.
    CoreStatus start(const std::string & turn_id);
    /// Queue one nonempty chunk within the pending and cumulative byte budgets.
    CoreStatus append_text(const std::string & turn_id, const std::string & text);
    /// Seal input. Queued text remains readable.
    CoreStatus end_input(const std::string & turn_id);
    /// Discard pending input and retain admission until the transport finishes cancellation.
    CoreStatus request_cancel(const std::string & turn_id);

    /// Release admission after cancellation.
    /// @pre The worker has stopped and no queued or in-flight audio for this turn can still be sent.
    CoreStatus acknowledge_cancel_after_output_fence(const std::string & turn_id);
    /// Release admission after input ends and the pending queue drains.
    CoreStatus complete(const std::string & turn_id);
    /// Discard pending input and release admission after a terminal error.
    CoreStatus fail(const std::string & turn_id);

    /// Move out the oldest pending chunk, or return an empty optional.
    std::optional<std::string> take_text(const std::string & turn_id);
    /// Look up an accepted ID including completed turns.
    std::optional<TurnState> turn_state(const std::string & turn_id) const;
    /// Return the admitted ID, including during cancellation.
    std::optional<std::string> active_turn_id() const;
    /// Unread text bytes in the core, excluding data transferred to the worker.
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

/// Return the stable diagnostic spelling for a validation result.
const char *to_string(CoreStatus status) noexcept;
/// Return the stable diagnostic spelling for a turn state.
const char *to_string(TurnState state) noexcept;

} // namespace sura_server
