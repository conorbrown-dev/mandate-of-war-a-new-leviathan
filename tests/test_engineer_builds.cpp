#include <cmath>
#include <stdexcept>
#include <vector>

#include "simulation/simulation.hpp"
#include "test_framework.hpp"

using namespace rts;

// An engineer walks to a build site and places the order there (S12). This was
// GDScript's job in main.gd; now it is a command and a system in the tick.

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

constexpr FactionId kSide = FactionId::INDUSTRIAL_EXPERIMENTAL;
constexpr uint16_t kAirfield = 100 + 2;  // structure type 2
constexpr uint16_t kOutpost = 100 + 0;

struct Camp {
    Simulation simulation;
    EntityId engineer = INVALID_ENTITY;
    EntityId line = INVALID_ENTITY;
    Camp() {
        simulation.terrain().load_from_file("godot/project/scenarios/terrain.json");
        simulation.configure_world_size(40000.0f, 40000.0f);
        simulation.configure_theater_landmasses(-12500.0f, 0.0f, 14000.0f, 38000.0f, 12500.0f, 0.0f, 14000.0f, 38000.0f);
        simulation.start();
        simulation.enable_ai(false);
        simulation.create_faction_base(kSide, -17500.0f, -1500.0f);
        engineer = static_cast<EntityId>(simulation.create_unit_with_type(-17500.0f, -1500.0f, UnitType::INDUSTRIAL_ENGINEERING, kSide));
        line = simulation.production_manager().faction_line(kSide);
    }
    size_t queued() { return simulation.production_manager().production_lines().at(line).queue.size(); }
    size_t pending() {
        const auto found = simulation.order_state().pending_builds.find(engineer);
        return found == simulation.order_state().pending_builds.end() ? 0 : found->second.size();
    }
    bool run_until_idle(int limit = 6000) {
        for (int tick = 0; tick < limit && pending() > 0; ++tick) simulation.step();
        return pending() == 0;
    }
};
}  // namespace

TEST(an_engineer_walks_to_the_site_and_places_the_structure_when_it_arrives) {
    Camp camp;
    check(camp.simulation.engineer_build_refusal(camp.engineer, kSide, kOutpost, -15500.0f, -1500.0f).empty(), "the site is acceptable");
    check(camp.simulation.issue_engineer_build_command(camp.engineer, kSide, kOutpost, -15500.0f, -1500.0f) == 1, "the order is queued");
    check(camp.pending() == 0, "issuing it changes nothing yet");
    camp.simulation.step();
    check(camp.pending() == 1 && camp.queued() == 0, "the next tick sends the engineer, and nothing is placed yet");
    const auto& build = camp.simulation.order_state().pending_builds.at(camp.engineer).front();
    check(build.started && build.target.x == -15500.0f, "the build is under way toward its site");
    // It stops short of the footprint, on the side it came from.
    check(build.approach.x < build.target.x - 7.0f, "the engineer will stand clear of the site, on the side it came from");
    check(camp.run_until_idle(), "the engineer arrives and the order is placed");
    check(camp.queued() == 1, "the structure is now in the production queue");
    const auto& placed = camp.simulation.order_state().placed_builds;
    check(placed.size() == 1 && placed[0].engineer == camp.engineer && placed[0].build_type == kOutpost && placed[0].target.x == -15500.0f,
          "and the hand-over is in the log of placed builds, for the presentation to read");
    const auto* position = camp.simulation.component_manager().get_component<Position>(camp.engineer);
    const float travelled = std::hypot(position->x - -17500.0f, position->y - -1500.0f);
    check(travelled > 500.0f, "and the engineer really walked there");
}

TEST(a_row_of_builds_is_done_in_the_order_given) {
    Camp camp;
    check(camp.simulation.issue_engineer_build_command(camp.engineer, kSide, kOutpost, -15500.0f, -1500.0f, false) == 1, "first order queued");
    camp.simulation.step();
    check(camp.simulation.issue_engineer_build_command(camp.engineer, kSide, kAirfield, -14000.0f, -1500.0f, true) == 1, "second order added to the list");
    camp.simulation.step();
    check(camp.pending() == 2, "two builds are waiting");
    const auto& builds = camp.simulation.order_state().pending_builds.at(camp.engineer);
    check(builds[0].started && !builds[1].started, "only the first has started");
    check(builds[0].build_type == kOutpost && builds[1].build_type == kAirfield, "in the order they were given");
    check(camp.run_until_idle(12000), "both are placed");
    check(camp.queued() + camp.simulation.production_manager().get_construction_count() == 2,
          "both structures were placed (one may already be built)");
}

TEST(a_new_order_replaces_the_list_and_a_move_drops_it) {
    Camp camp;
    camp.simulation.issue_engineer_build_command(camp.engineer, kSide, kOutpost, -15500.0f, -1500.0f);
    camp.simulation.step();
    camp.simulation.issue_engineer_build_command(camp.engineer, kSide, kAirfield, -14000.0f, -1500.0f, true);
    camp.simulation.step();
    check(camp.pending() == 2, "two waiting");
    camp.simulation.issue_engineer_build_command(camp.engineer, kSide, kOutpost, -16000.0f, -1500.0f, false);
    camp.simulation.step();
    check(camp.pending() == 1 && camp.simulation.order_state().pending_builds.at(camp.engineer).front().target.x == -16000.0f,
          "an order that is not added replaces the list");
    check(camp.simulation.issue_move_commands({camp.engineer}, kSide, -17000.0f, -1500.0f, 3.0f, false) == 1, "the engineer is told to move");
    camp.simulation.step();
    static std::string detail;
    detail = "a move order drops what it was going to build; pending=" + std::to_string(camp.pending()) + " log=" + std::to_string(camp.simulation.command_log().size());
    if (!camp.simulation.command_log().empty()) detail += " last type=" + std::to_string(camp.simulation.command_log().back().cmd_type);
    check(camp.pending() == 0, detail.c_str());
    for (int tick = 0; tick < 200; ++tick) camp.simulation.step();
    check(camp.queued() == 0, "and nothing is placed");
}

TEST(a_dead_engineer_places_nothing) {
    Camp camp;
    camp.simulation.issue_engineer_build_command(camp.engineer, kSide, kOutpost, -15500.0f, -1500.0f);
    camp.simulation.step();
    check(camp.pending() == 1, "under way");
    camp.simulation.destroy_unit(camp.engineer);
    camp.simulation.step();
    check(camp.pending() == 0 && camp.queued() == 0, "the build goes with the engineer");
}

TEST(a_build_order_is_refused_for_the_wrong_unit_side_or_site) {
    Camp camp;
    const auto tank = static_cast<EntityId>(camp.simulation.create_unit_with_type(-17400.0f, -1500.0f, UnitType::INDUSTRIAL_MBT, kSide));
    check(!camp.simulation.engineer_build_refusal(tank, kSide, kOutpost, -15500.0f, -1500.0f).empty(), "a tank cannot build");
    check(camp.simulation.issue_engineer_build_command(tank, kSide, kOutpost, -15500.0f, -1500.0f) == 0, "and the order is not queued");
    check(!camp.simulation.engineer_build_refusal(camp.engineer, FactionId::ELITE_PRECISION, kOutpost, -15500.0f, -1500.0f).empty(), "another side cannot use this engineer");
    check(!camp.simulation.engineer_build_refusal(camp.engineer, kSide, kOutpost, 0.0f, 0.0f).empty(), "a structure in the water is refused");
    check(!camp.simulation.engineer_build_refusal(camp.engineer, kSide, 100 + 9, -15500.0f, -1500.0f).empty(), "an unknown structure is refused");
}

TEST(engineer_builds_replay_to_the_same_state_on_every_tick) {
    const auto play = [](std::vector<uint64_t>& hashes) {
        Camp camp;
        for (int tick = 0; tick < 400; ++tick) {
            if (tick == 2) camp.simulation.issue_engineer_build_command(camp.engineer, kSide, kOutpost, -15500.0f, -1500.0f);
            if (tick == 30) camp.simulation.issue_engineer_build_command(camp.engineer, kSide, kAirfield, -14000.0f, -1500.0f, true);
            camp.simulation.step();
            hashes.push_back(camp.simulation.full_state_hash());
        }
    };
    std::vector<uint64_t> first, second;
    play(first);
    play(second);
    check(first == second, "the same orders at the same ticks give the same state, including the pending builds");
    check(first[1] != first[10], "and the builds really changed it");
    check(first.back() != first[100], "including the log of placed builds");
}
