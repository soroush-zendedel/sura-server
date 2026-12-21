#include "check.hpp"
#include "sura-server/protocol_core.hpp"

#include <future>
#include <thread>

using namespace sura_server;

int main() {
    CoreLimits invalid;
    invalid.max_pending_text_bytes = invalid.max_turn_text_bytes + 1;
    try {
        ProtocolCore rejected(invalid);
        CHECK(false);
    } catch (const std::invalid_argument &) {
    }

    auto gate = std::make_shared<InferenceAdmission>();
    ProtocolCore client({}, gate);
    client.set_service_state(ServiceState::ready);
    CHECK(!gate->try_acquire(0));
    CHECK(gate->try_acquire(7));
    gate->release(8);
    CHECK(!gate->try_acquire_maintenance());
    gate->release(7);
    CHECK(gate->try_acquire_maintenance());
    CHECK(!gate->try_acquire_maintenance());
    CHECK(client.start("a") == CoreStatus::busy);
    gate->release_maintenance();
    CHECK(client.start("a") == CoreStatus::accepted);
    CHECK(client.acknowledge_cancel_after_output_fence("a") == CoreStatus::invalid_state);
    CHECK(client.append_text("a", "waiting") == CoreStatus::accepted);
    CHECK(client.end_input("a") == CoreStatus::accepted);
    CHECK(client.request_cancel("a") == CoreStatus::accepted);
    CHECK(client.pending_text_bytes() == 0);
    CHECK(!client.take_text("a"));
    CHECK(!gate->try_acquire_maintenance());
    CHECK(client.complete("a") == CoreStatus::invalid_state);
    CHECK(client.acknowledge_cancel_after_output_fence("a") == CoreStatus::accepted);
    CHECK(gate->try_acquire_maintenance());
    gate->release_maintenance();

    // Hold the winning reservation through both joins, independent of scheduling.
    std::promise<void> start;
    const auto ready = start.get_future().share();
    bool inference = false;
    bool maintenance = false;
    std::thread turn([&] {
        ready.wait();
        inference = gate->try_acquire(9);
    });
    std::thread refresh([&] {
        ready.wait();
        maintenance = gate->try_acquire_maintenance();
    });
    start.set_value();
    turn.join();
    refresh.join();
    CHECK(inference != maintenance);
    if (inference)
        gate->release(9);
    else
        gate->release_maintenance();
    CHECK(client.start("b") == CoreStatus::accepted);
    CHECK(client.fail("b") == CoreStatus::accepted);
}
