// Focused executable checks for protocol-core bounds, turn lifecycle, and admission behavior.
#include "sura-server/protocol_core.hpp"

#include "check.hpp"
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

    CHECK(core.start("a") == CoreStatus::not_ready);
    core.set_service_state(ServiceState::ready);
    CHECK(core.start("") == CoreStatus::invalid);
    CHECK(core.start("12345") == CoreStatus::invalid);
    CHECK(core.start("a") == CoreStatus::accepted);
    CHECK(other_connection.start("rmt") == CoreStatus::busy);
    CHECK(core.start("b") == CoreStatus::busy);
    CHECK(core.append_text("missing", "x") == CoreStatus::unknown_turn);
    CHECK(core.append_text("a", "") == CoreStatus::invalid);
    CHECK(core.append_text("a", "12345") == CoreStatus::limit_exceeded);
    CHECK(core.append_text("a", "1234") == CoreStatus::accepted);
    CHECK(core.append_text("a", "xy") == CoreStatus::limit_exceeded);
    CHECK(core.pending_text_bytes() == 4);
    auto chunk = core.take_text("a");
    CHECK(chunk && *chunk == "1234");
    CHECK(core.pending_text_bytes() == 0);
    CHECK(core.append_text("a", "abcd") == CoreStatus::accepted);
    CHECK(core.take_text("a").value() == "abcd");
    CHECK(core.append_text("a", "efgh") == CoreStatus::accepted);
    CHECK(core.append_text("a", "i") == CoreStatus::limit_exceeded);
    CHECK(core.end_input("a") == CoreStatus::accepted);
    CHECK(core.append_text("a", "z") == CoreStatus::turn_closed);
    CHECK(core.complete("a") == CoreStatus::invalid_state);
    CHECK(core.take_text("a").value() == "efgh");
    CHECK(core.complete("a") == CoreStatus::accepted);
    CHECK(other_connection.start("rmt") == CoreStatus::accepted);
    CHECK(other_connection.request_cancel("rmt") == CoreStatus::accepted);
    CHECK(other_connection.acknowledge_cancel_after_output_fence("rmt") == CoreStatus::accepted);
    CHECK(core.start("a") == CoreStatus::duplicate_turn);
    CHECK(core.start("b") == CoreStatus::accepted);
    CHECK(core.append_text("b", "data") == CoreStatus::accepted);
    CHECK(core.request_cancel("b") == CoreStatus::accepted);
    CHECK(core.turn_state("b") == TurnState::cancel_pending);
    CHECK(core.active_turn_id() == std::optional<std::string>("b"));
    CHECK(core.acknowledge_cancel_after_output_fence("b") == CoreStatus::accepted);
    CHECK(core.turn_state("b") == TurnState::cancelled);
    CHECK(!core.active_turn_id());
    CHECK(core.start("c") == CoreStatus::accepted);
    CHECK(core.append_text("c", "bad") == CoreStatus::accepted);
    CHECK(core.fail("c") == CoreStatus::accepted);
    CHECK(core.turn_state("c") == TurnState::failed);
    CHECK(core.pending_text_bytes() == 0);
    CHECK(core.start("d") == CoreStatus::limit_exceeded);

    core.set_service_state(ServiceState::stopping);
    CHECK(core.start("d") == CoreStatus::not_ready);
    CHECK(std::string(to_string(CoreStatus::busy)) == "busy");
    CHECK(std::string(to_string(TurnState::cancel_pending)) == "cancel_pending");
}
