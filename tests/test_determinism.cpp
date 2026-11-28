// The determinism test (S27): the same seed and the same commands twice give the same full-state
// hash after every tick. The other tests compare less often (a save's bytes at the end, a replay
// every 100 ticks, lockstep peers every 20), and the cross-platform golden compares one build with
// another at intervals; this one is the rule itself, tick by tick.
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "content/file_host_io.hpp"
#include "content/match_replay.hpp"
#include "fx.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"

using namespace rts;

namespace {

constexpr std::uint32_t kTicks = 300;

ReplaySetup setup_with(std::uint64_t seed) {
    ReplaySetup setup;
    setup.scenario_id = "broken_strait";
    setup.map_size_km = 40;
    setup.has_seed = true;
    setup.seed = seed;
    return setup;
}

void start(Simulation& s, std::uint64_t seed) {
    content::install_file_host_io();
    const std::string problem = content::start_world(s, setup_with(seed));
    if (!problem.empty()) throw std::runtime_error(problem);
}

// The player's orders, given at the same ticks in every run. The AI gives its own.
void give_orders(Simulation& s) {
    const WorldSummary& world = s.world_summary();
    const auto player = static_cast<FactionId>(world.faction[0]);
    switch (s.simulation_tick()) {
        case 0:
            s.issue_queue_unit_command(player, UnitType::ELITE_MAIN_BATTLE_TANK, fx(-12000.0f), fx(500.0f));
            s.issue_engineer_build_command(world.engineer[0], player, 102, fx(-12500.0f), fx(900.0f));
            break;
        case 5: s.issue_fuel_shipment_command(player, true); break;
        case 40: s.issue_move_commands({world.engineer[0]}, player, fx(-12600.0f), fx(-300.0f), fx(10.0f)); break;
        case 200: s.issue_stop_commands({world.engineer[0]}, player); break;
        default: break;
    }
}

}  // namespace

TEST(the_same_seed_and_commands_twice_give_the_same_hash_after_every_tick) {
    std::vector<std::uint64_t> first_run;
    std::size_t orders = 0;
    {
        Simulation s;
        start(s, 42);
        first_run.push_back(s.full_state_hash());
        for (std::uint32_t tick = 0; tick < kTicks; ++tick) {
            give_orders(s);
            s.step();
            first_run.push_back(s.full_state_hash());
        }
        orders = s.command_log().size();
    }
    if (orders < 10) throw std::runtime_error("the match ran too few orders to prove anything");

    // The second run has another match stepping beside it: anything the two shared outside their own
    // state would show.
    Simulation again, neighbour;
    start(again, 42);
    start(neighbour, 7);
    if (neighbour.full_state_hash() == first_run.front()) {
        throw std::runtime_error("another seed built the same world, so the hash would not notice a difference");
    }
    for (std::uint32_t tick = 0; tick <= kTicks; ++tick) {
        if (again.full_state_hash() != first_run[tick]) {
            throw std::runtime_error("the second run differs from the first after tick " + std::to_string(tick));
        }
        if (tick == kTicks) break;
        give_orders(again);
        again.step();
        neighbour.step();
    }
    if (again.command_log().size() != orders) throw std::runtime_error("the two runs applied different orders");
}
