// Focused executable checks for protocol-core bounds, turn lifecycle, and admission behavior.
#include "sura-server/protocol_core.hpp"

#include <cassert>
#include <memory>
#include <string>

using namespace sura_server;

int main() {
    CoreLimits limits;
    limits.max_turn_id_bytes = 4;
    limits.max_text_chunk_bytes = 4;
    limits.max_pending_text_bytes = 5;
    limits.max_turn_text_bytes = 12;
    limits.max_turns_per_session = 3;
    auto admission = std::make_shared<InferenceAdmission>();
    ProtocolCore core(limits, admission);
    ProtocolCore other_connection(limits, admission);
    other_connection.set_service_state(ServiceState::ready);

    assert(core.start("a") == CoreStatus::not_ready);
    core.set_service_state(ServiceState::ready);
    assert(core.start("") == CoreStatus::invalid);
    assert(core.start("12345") == CoreStatus::invalid);
    assert(core.start("a") == CoreStatus::accepted);
    assert(other_connection.start("rmt") == CoreStatus::busy);
    assert(core.start("b") == CoreStatus::busy);
    assert(core.append_text("missing", "x") == CoreStatus::unknown_turn);
    assert(core.append_text("a", "") == CoreStatus::invalid);
    assert(core.append_text("a", "12345") == CoreStatus::limit_exceeded);
    assert(core.append_text("a", "1234") == CoreStatus::accepted);
    assert(core.append_text("a", "xy") == CoreStatus::limit_exceeded);
    assert(core.pending_text_bytes() == 4);
    auto chunk = core.take_text("a");
    assert(chunk && *chunk == "1234");
    assert(core.pending_text_bytes() == 0);
    assert(core.append_text("a", "abcd") == CoreStatus::accepted);
    assert(core.take_text("a").value() == "abcd");
    assert(core.append_text("a", "efgh") == CoreStatus::accepted);
    assert(core.append_text("a", "i") == CoreStatus::limit_exceeded);
    assert(core.end_input("a") == CoreStatus::accepted);
    assert(core.append_text("a", "z") == CoreStatus::turn_closed);
    assert(core.complete("a") == CoreStatus::invalid_state);
    assert(core.take_text("a").value() == "efgh");
    assert(core.complete("a") == CoreStatus::accepted);
    assert(other_connection.start("rmt") == CoreStatus::accepted);
    assert(other_connection.request_cancel("rmt") == CoreStatus::accepted);
    assert(other_connection.acknowledge_cancel_after_output_fence("rmt") == CoreStatus::accepted);
    assert(core.start("a") == CoreStatus::duplicate_turn);
    assert(core.start("b") == CoreStatus::accepted);
    assert(core.append_text("b", "data") == CoreStatus::accepted);
    assert(core.request_cancel("b") == CoreStatus::accepted);
    assert(core.turn_state("b") == TurnState::cancel_pending);
    assert(core.active_turn_id() == std::optional<std::string>("b"));
    assert(core.acknowledge_cancel_after_output_fence("b") == CoreStatus::accepted);
    assert(core.turn_state("b") == TurnState::cancelled);
    assert(!core.active_turn_id());
    assert(core.start("c") == CoreStatus::accepted);
    assert(core.append_text("c", "bad") == CoreStatus::accepted);
    assert(core.fail("c") == CoreStatus::accepted);
    assert(core.turn_state("c") == TurnState::failed);
    assert(core.pending_text_bytes() == 0);
    assert(core.start("d") == CoreStatus::limit_exceeded);

    core.set_service_state(ServiceState::stopping);
    assert(core.start("d") == CoreStatus::not_ready);
    assert(std::string(to_string(CoreStatus::busy)) == "busy");
    assert(std::string(to_string(TurnState::cancel_pending)) == "cancel_pending");
}
