// The order sink (Simulation::set_order_sink, encode_orders): how a network match takes every
// host order for itself, and how a view builds an order's commands without giving it.
#include <stdexcept>
#include <string>
#include <vector>

#include "content/file_host_io.hpp"
#include "content/scenario_loader.hpp"
#include "simulation/command_manager.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {

void check(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error(reason);
}

void shipped_world(Simulation& simulation, bool ai) {
    content::install_file_host_io();
    ScenarioDefinition definition;
    check(content::load_scenario("data/scenarios/broken_strait/scenario.json", definition).empty(), "scenario loads");
    definition.layout.present = false;
    check(simulation.build_world(definition).empty(), "world builds");
    test_access(simulation).enable_ai(ai);
}

}  // namespace

TEST(an_encoded_order_is_what_would_have_been_queued_and_changes_nothing) {
    Simulation simulation, twin;
    shipped_world(simulation, false);
    shipped_world(twin, false);
    simulation.step();
    twin.step();
    const EntityId engineer = simulation.world_summary().engineer[0];
    const Fixed x = simulation.get_unit_x(engineer) + Fixed::from_int(300), y = simulation.get_unit_y(engineer);
    const uint64_t before = simulation.full_state_hash();

    const auto encoded = simulation.encode_orders([&] {
        check(simulation.issue_move_commands({engineer}, FactionId::ELITE_PRECISION, x, y, Fixed::from_int(4)) == 1, "move");
        check(simulation.issue_stop_commands({engineer}, FactionId::ELITE_PRECISION) == 1, "stop");
    });
    check(encoded.size() == 2, "both orders were encoded");
    check(test_access(simulation).command_manager().local_command_count() == 0, "nothing was queued");
    check(simulation.full_state_hash() == before, "encoding changes no state at all");

    check(twin.issue_move_commands({engineer}, FactionId::ELITE_PRECISION, x, y, Fixed::from_int(4)) == 1, "move");
    check(twin.issue_stop_commands({engineer}, FactionId::ELITE_PRECISION) == 1, "stop");
    check(test_access(simulation).command_manager().inject_local_commands(encoded), "the encoded commands go into the queue");
    check(simulation.full_state_hash() == twin.full_state_hash(), "and the queue is exactly what issuing would have made");

    // The sink is gone again: the next order is queued as usual.
    check(twin.issue_stop_commands({engineer}, FactionId::ELITE_PRECISION) == 1 &&
          test_access(twin).command_manager().local_command_count() == 3, "queued as usual");
    test_access(simulation).command_manager().clear_local_commands();
    check(simulation.issue_stop_commands({engineer}, FactionId::ELITE_PRECISION) == 1 &&
          test_access(simulation).command_manager().local_command_count() == 1, "queued as usual after encoding");
}

TEST(an_order_sink_takes_every_host_order_and_may_refuse_it) {
    Simulation simulation;
    shipped_world(simulation, false);
    simulation.step();
    const EntityId engineer = simulation.world_summary().engineer[0];
    const Fixed x = simulation.get_unit_x(engineer) + Fixed::from_int(300), y = simulation.get_unit_y(engineer);
    std::vector<InputCommand> taken;
    bool accept = true;
    simulation.set_order_sink([&](const std::vector<InputCommand>& commands) {
        if (accept) taken.insert(taken.end(), commands.begin(), commands.end());
        return accept;
    });
    // One of each kind of issuer that the opening position allows. That every issuer goes through
    // submit_commands is also checked in the sources (tools/check_bridge_methods.py).
    size_t sent = 0;
    sent += simulation.issue_move_commands({engineer}, FactionId::ELITE_PRECISION, x, y, Fixed::from_int(4));
    sent += simulation.issue_stop_commands({engineer}, FactionId::ELITE_PRECISION);
    sent += simulation.issue_harvest_commands({engineer}, FactionId::ELITE_PRECISION, Fixed::zero(), Fixed::zero());
    sent += simulation.issue_queue_unit_command(FactionId::ELITE_PRECISION, UnitType::ELITE_MAIN_BATTLE_TANK, x, y);
    sent += simulation.issue_fuel_shipment_command(FactionId::ELITE_PRECISION, false);
    check(sent >= 3 && taken.size() == sent, "the sink was handed " + std::to_string(taken.size()) + " of " + std::to_string(sent));
    check(test_access(simulation).command_manager().local_command_count() == 0, "and nothing was queued");

    accept = false;
    check(simulation.issue_stop_commands({engineer}, FactionId::ELITE_PRECISION) == 0, "a refused order says so");
    check(test_access(simulation).command_manager().local_command_count() == 0, "and is not queued either");

    // A new match keeps the host's setting.
    simulation.stop();   // no other world may take the place of a match under way
    shipped_world(simulation, false);
    check(simulation.issue_stop_commands({simulation.world_summary().engineer[0]}, FactionId::ELITE_PRECISION) == 0,
          "a new match does not drop the sink");
}

TEST(the_ais_own_orders_never_go_to_the_order_sink) {
    Simulation with_sink, without;
    shipped_world(with_sink, true);
    shipped_world(without, true);
    size_t taken = 0;
    with_sink.set_order_sink([&](const std::vector<InputCommand>& commands) {
        taken += commands.size();
        return true;
    });
    for (int tick = 0; tick < 300; ++tick) {
        with_sink.step();
        without.step();
    }
    check(!without.command_log().empty(), "the AI gave orders in this match");
    check(taken == 0, "none of them reached the sink");
    check(with_sink.full_state_hash() == without.full_state_hash(), "and the match went exactly as without one");
    check(with_sink.issue_stop_commands({with_sink.world_summary().engineer[0]}, FactionId::ELITE_PRECISION) == 1 && taken == 1,
          "a host order after the ticks still does");
}
