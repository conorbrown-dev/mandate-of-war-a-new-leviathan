#include <cmath>
#include <optional>
#include <stdexcept>
#include <vector>

#include "simulation/simulation.hpp"
#include "engineer_builds.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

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
        test_access(simulation).terrain().load_from_file("godot/project/scenarios/terrain.json");
        test_access(simulation).configure_world_size(fx(40000.0f), fx(40000.0f));
        test_access(simulation).configure_theater_landmasses(fx(-12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f), fx(12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f));
        simulation.start();
        test_access(simulation).enable_ai(false);
        test_access(simulation).create_faction_base(kSide, fx(-17500.0f), fx(-1500.0f));
        engineer = static_cast<EntityId>(test_access(simulation).create_unit_with_type(fx(-17500.0f), fx(-1500.0f), UnitType::INDUSTRIAL_ENGINEERING, kSide));
        line = test_access(simulation).production_manager().faction_line(kSide);
    }
    size_t queued() { return test_access(simulation).production_manager().production_lines().at(line).queue.size(); }
    size_t pending() {
        const auto* builds = test_access(simulation).component_manager().get_component<EngineerBuilds>(engineer);
        return builds ? builds->list.size() : 0;
    }
    bool run_until_idle(int limit = 6000) {
        for (int tick = 0; tick < limit && pending() > 0; ++tick) simulation.step();
        return pending() == 0;
    }
};
}  // namespace

TEST(an_engineer_walks_to_the_site_and_places_the_structure_when_it_arrives) {
    Camp camp;
    check(camp.simulation.engineer_build_refusal(camp.engineer, kSide, kOutpost, fx(-15500.0f), fx(-1500.0f)).empty(), "the site is acceptable");
    check(camp.simulation.issue_engineer_build_command(camp.engineer, kSide, kOutpost, fx(-15500.0f), fx(-1500.0f)) == 1, "the order is queued");
    check(camp.pending() == 0, "issuing it changes nothing yet");
    camp.simulation.step();
    check(camp.pending() == 1 && camp.queued() == 0, "the next tick sends the engineer, and nothing is placed yet");
    const auto& build = waiting_of(camp.simulation, camp.engineer).front();
    check(build.started && build.target.x == fx(-15500.0f), "the build is under way toward its site");
    // It stops short of the footprint, on the side it came from.
    check(build.approach.x < build.target.x - fx(7.0f), "the engineer will stand clear of the site, on the side it came from");
    check(camp.run_until_idle(), "the engineer arrives and the order is placed");
    check(camp.queued() == 1, "the structure is now in the production queue");
    const auto& placed = camp.simulation.placed_builds();
    check(placed.size() == 1 && placed[0].engineer == camp.engineer && placed[0].build_type == kOutpost && placed[0].target.x == fx(-15500.0f),
          "and the hand-over is in the log of placed builds, for the presentation to read");
    const auto* position = test_access(camp.simulation).component_manager().get_component<Position>(camp.engineer);
    const float travelled = std::hypot(fl(position->x) - -17500.0f, fl(position->y) - -1500.0f);
    check(travelled > 500.0f, "and the engineer really walked there");
}

TEST(a_row_of_builds_is_done_in_the_order_given) {
    Camp camp;
    check(camp.simulation.issue_engineer_build_command(camp.engineer, kSide, kOutpost, fx(-15500.0f), fx(-1500.0f), false) == 1, "first order queued");
    camp.simulation.step();
    check(camp.simulation.issue_engineer_build_command(camp.engineer, kSide, kAirfield, fx(-14000.0f), fx(-1500.0f), true) == 1, "second order added to the list");
    camp.simulation.step();
    check(camp.pending() == 2, "two builds are waiting");
    const auto& builds = waiting_of(camp.simulation, camp.engineer);
    check(builds[0].started && !builds[1].started, "only the first has started");
    check(builds[0].build_type == kOutpost && builds[1].build_type == kAirfield, "in the order they were given");
    check(camp.run_until_idle(12000), "both are placed");
    check(camp.queued() + test_access(camp.simulation).production_manager().get_construction_count() == 2,
          "both structures were placed (one may already be built)");
}

TEST(a_new_order_replaces_the_list_and_a_move_drops_it) {
    Camp camp;
    camp.simulation.issue_engineer_build_command(camp.engineer, kSide, kOutpost, fx(-15500.0f), fx(-1500.0f));
    camp.simulation.step();
    camp.simulation.issue_engineer_build_command(camp.engineer, kSide, kAirfield, fx(-14000.0f), fx(-1500.0f), true);
    camp.simulation.step();
    check(camp.pending() == 2, "two waiting");
    camp.simulation.issue_engineer_build_command(camp.engineer, kSide, kOutpost, fx(-16000.0f), fx(-1500.0f), false);
    camp.simulation.step();
    check(camp.pending() == 1 && waiting_of(camp.simulation, camp.engineer).front().target.x == fx(-16000.0f),
          "an order that is not added replaces the list");
    check(camp.simulation.issue_move_commands({camp.engineer}, kSide, fx(-17000.0f), fx(-1500.0f), fx(3.0f), false) == 1, "the engineer is told to move");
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
    camp.simulation.issue_engineer_build_command(camp.engineer, kSide, kOutpost, fx(-15500.0f), fx(-1500.0f));
    camp.simulation.step();
    check(camp.pending() == 1, "under way");
    test_access(camp.simulation).destroy_unit(camp.engineer);
    camp.simulation.step();
    check(camp.pending() == 0 && camp.queued() == 0, "the build goes with the engineer");
}

TEST(an_engineer_stands_off_a_site_on_the_line_it_approaches_from) {
    // The engineer starts 300 m west and 400 m south of the site, so it waits on that same line.
    Camp diagonal;
    const auto walker = static_cast<EntityId>(test_access(diagonal.simulation).create_unit_with_type(fx(-15800.0f), fx(-1900.0f), UnitType::INDUSTRIAL_ENGINEERING, kSide));
    check(diagonal.simulation.issue_engineer_build_command(walker, kSide, kOutpost, fx(-15500.0f), fx(-1500.0f)) == 1, "the order is queued");
    diagonal.simulation.step();
    const auto& build = waiting_of(diagonal.simulation, walker).front();
    const float back_x = fl(build.approach.x - build.target.x), back_y = fl(build.approach.y - build.target.y);
    const float distance = std::sqrt(back_x * back_x + back_y * back_y);
    check(distance > 7.0f, "clear of the site");
    check(std::abs(back_x / distance + 0.6f) < 0.001f && std::abs(back_y / distance + 0.8f) < 0.001f, "toward where it came from");

    // Standing on the site there is no such line, so it backs off to the west.
    Camp on_top;
    const auto stander = static_cast<EntityId>(test_access(on_top.simulation).create_unit_with_type(fx(-15500.0f), fx(-1500.0f), UnitType::INDUSTRIAL_ENGINEERING, kSide));
    check(on_top.simulation.issue_engineer_build_command(stander, kSide, kOutpost, fx(-15500.0f), fx(-1500.0f)) == 1, "the order is queued on the spot");
    on_top.simulation.step();
    const auto& here = waiting_of(on_top.simulation, stander).front();
    check(here.approach.x < here.target.x - fx(7.0f) && std::abs(fl(here.approach.y - here.target.y)) < 0.001f, "due west of the site");
}

TEST(a_build_order_is_refused_for_the_wrong_unit_side_or_site) {
    Camp camp;
    const auto tank = static_cast<EntityId>(test_access(camp.simulation).create_unit_with_type(fx(-17400.0f), fx(-1500.0f), UnitType::INDUSTRIAL_MBT, kSide));
    check(!camp.simulation.engineer_build_refusal(tank, kSide, kOutpost, fx(-15500.0f), fx(-1500.0f)).empty(), "a tank cannot build");
    check(camp.simulation.issue_engineer_build_command(tank, kSide, kOutpost, fx(-15500.0f), fx(-1500.0f)) == 0, "and the order is not queued");
    check(!camp.simulation.engineer_build_refusal(camp.engineer, FactionId::ELITE_PRECISION, kOutpost, fx(-15500.0f), fx(-1500.0f)).empty(), "another side cannot use this engineer");
    check(!camp.simulation.engineer_build_refusal(camp.engineer, kSide, kOutpost, fx(0.0f), fx(0.0f)).empty(), "a structure in the water is refused");
    check(!camp.simulation.engineer_build_refusal(camp.engineer, kSide, 100 + 9, fx(-15500.0f), fx(-1500.0f)).empty(), "an unknown structure is refused");
}

TEST(engineer_builds_replay_to_the_same_state_on_every_tick) {
    const auto play = [](std::vector<uint64_t>& hashes) {
        Camp camp;
        for (int tick = 0; tick < 400; ++tick) {
            if (tick == 2) camp.simulation.issue_engineer_build_command(camp.engineer, kSide, kOutpost, fx(-15500.0f), fx(-1500.0f));
            if (tick == 30) camp.simulation.issue_engineer_build_command(camp.engineer, kSide, kAirfield, fx(-14000.0f), fx(-1500.0f), true);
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

// Where a structure order may be put (R1). main.gd used to decide this; the figures are what it
// did: boxes of the two footprints and one navigation cell between them (125 m here, so two 60 m
// outposts need 185 m), and a refused spot searched on four rings of sixteen directions.
namespace {
// A flat theatre of this width: every spot well inside the western landmass can be built on.
struct Flat {
    Simulation simulation;
    EntityId engineer = INVALID_ENTITY;
    explicit Flat(float width = 40000.0f) {
        test_access(simulation).configure_world_size(fx(width), fx(width));
        const float west = -0.3125f * width, wide = 0.35f * width, tall = 0.95f * width;
        test_access(simulation).configure_theater_landmasses(fx(west), fx(0.0f), fx(wide), fx(tall), fx(-west), fx(0.0f), fx(wide), fx(tall));
        simulation.start();
        test_access(simulation).enable_ai(false);
        test_access(simulation).create_faction_base(kSide, fx(-0.4375f * width), fx(-1500.0f));
        engineer = static_cast<EntityId>(test_access(simulation).create_unit_with_type(fx(-0.4375f * width), fx(-1500.0f), UnitType::INDUSTRIAL_ENGINEERING, kSide));
    }
    std::optional<Simulation::SitePlace> resolve(float x, float y, float tolerance = 0.0f, uint8_t structure = 0) {
        return simulation.resolve_structure_site(engineer, structure, fx(x), fx(y), fx(tolerance));
    }
    bool order(float x, float y, bool queued = false, uint16_t build = kOutpost) {
        return simulation.issue_engineer_build_command(engineer, kSide, build, fx(x), fx(y), queued) == 1;
    }
    // The command as a view could send it without asking first.
    void send(float x, float y, bool queued) {
        simulation.issue_commands({engineer}, kSide, CommandType::ENGINEER_BUILD, fx(x), fx(y),
                                  kOutpost | (queued ? Simulation::ENGINEER_BUILD_QUEUE_FLAG : 0u));
    }
    size_t pending() {
        const auto* builds = test_access(simulation).component_manager().get_component<EngineerBuilds>(engineer);
        return builds ? builds->list.size() : 0;
    }
};
}  // namespace

TEST(a_structure_may_not_overlap_one_the_engineer_is_waiting_to_build) {
    Flat flat;
    check(flat.resolve(-15500.0f, -1500.0f).has_value(), "clear ground is taken");
    check(flat.order(-15500.0f, -1500.0f), "the first build is ordered");
    for (const char* stage : {"queued, before any tick", "in the engineer's list"}) {
        check(!flat.resolve(-15500.0f, -1500.0f, 500.0f), stage);   // pointing at it is never moved
        check(!flat.resolve(-15315.125f, -1500.0f), "184.875 m to the side overlaps");
        check(!flat.resolve(-15500.0f, -1685.0f + 0.125f), "184.875 m along the other way overlaps");
        const auto beside = flat.resolve(-15315.0f, -1500.0f);
        check(beside.has_value() && !beside->moved, "exactly touching, 185 m, is clear");
        check(flat.resolve(-15315.0f, -1315.125f).has_value(), "clear in one direction is clear");
        check(!flat.resolve(-15315.125f, -1315.125f), "overlapping in both is not");
        check(!flat.order(-15400.0f, -1500.0f, true) && !flat.order(-15400.0f, -1500.0f, false), "the order is refused too");
        check(flat.simulation.engineer_build_refusal(flat.engineer, kSide, kOutpost, fx(-15400.0f), fx(-1500.0f)) ==
              "SITE TAKEN BY A WAITING BUILD", "and says why");
        check(flat.simulation.structure_site_occupied(flat.engineer, 0, fx(-15400.0f), fx(-1500.0f)) &&
              !flat.simulation.structure_site_occupied(INVALID_ENTITY, 0, fx(-15400.0f), fx(-1500.0f)), "it is this engineer's list");
        flat.simulation.step();
    }
}

TEST(an_order_that_replaces_the_list_also_replaces_what_is_waited_for) {
    Flat flat;
    check(flat.order(-15500.0f, -1500.0f), "first");
    flat.simulation.step();
    check(flat.order(-14500.0f, -1500.0f, false), "a replacement, not yet run");
    check(flat.resolve(-15500.0f, -1500.0f).has_value(), "the replaced site is free again at once");
    check(!flat.resolve(-14500.0f, -1500.0f).has_value(), "and the new one is taken");
    check(flat.order(-13500.0f, -1500.0f, true) && !flat.resolve(-13500.0f, -1500.0f), "a build added after it is waited for too");
}

TEST(a_command_that_overlaps_a_waiting_build_is_rejected_when_it_runs) {
    Flat flat;
    flat.send(-15500.0f, -1500.0f, false);
    flat.send(-15400.0f, -1500.0f, true);    // nobody asked: it overlaps the first
    flat.send(-15200.0f, -1500.0f, true);    // clear
    flat.simulation.step();
    check(flat.pending() == 2, "the overlapping build is not taken on");
    flat.send(-15500.0f, -1500.0f, false);   // replacing over its own waiting site is refused as well
    flat.simulation.step();
    check(flat.pending() == 2, "and a refused order changes nothing");
}

TEST(a_build_accepted_before_its_place_was_rounded_still_runs) {
    // 25 km: a cell is 78.125 m, so two outposts need 138.125 m, and a command carries whole metres.
    Flat flat(25000.0f);
    check(flat.order(-9000.0f, -1500.0f), "first");
    flat.simulation.step();
    check(flat.order(-8861.8f, -1500.0f, true), "138.2 m away is accepted");
    flat.simulation.step();
    check(flat.pending() == 2, "and taken on, although the command rounds it to 138 m away");
}

TEST(a_click_that_misses_buildable_ground_moves_to_the_nearest_ring) {
    Flat flat;
    // The western landmass ends at x = -5500: an outpost centred at -5520 hangs over the water.
    check(!flat.resolve(-5520.0f, 0.0f), "without tolerance the spot is refused");
    check(!flat.resolve(-5520.0f, 0.0f, 4.0f), "and with too little");
    const auto moved = flat.resolve(-5520.0f, 0.0f, 100.0f);
    // Ring 1 is 25 m. East and the next five steps still reach the water; step 6, 135 degrees, is
    // the first that does not: 25 * 0.7071 = 17.68 m west and south, on a 1/256 m step.
    check(moved.has_value() && moved->moved, "it is moved");
    check(std::abs(fl(moved->x) - (-5537.677f)) < 0.01f && std::abs(fl(moved->y) - 17.677f) < 0.01f, "to the sixth step of the first ring");
    check(moved->x.raw() % 256 == 0 && moved->y.raw() % 256 == 0, "on a step a host's numbers hold");
    check(flat.simulation.validate_structure_placement(0, moved->x, moved->y), "which can be built on");
    check(flat.order(fl(moved->x), fl(moved->y)), "and ordered");
    check(!flat.resolve(-5520.0f, 0.0f, 100.0f).has_value() || flat.resolve(-5520.0f, 0.0f, 100.0f)->x != moved->x,
          "the search passes over a waiting site");
    check(!flat.resolve(-5520.0f, 0.0f, 100.0f, 9).has_value(), "an unknown structure has no site");
}

TEST(claimed_ground_under_the_pointer_is_refused_not_moved) {
    Flat flat;
    check(!flat.resolve(-17500.0f, -1500.0f, 2000.0f), "the command post is never stepped around");
    check(test_access(flat.simulation).queue_structure(test_access(flat.simulation).production_manager().faction_line(kSide), kSide, 0, fx(-15500.0f), fx(-1500.0f)), "claimed");
    check(!flat.resolve(-15400.0f, -1500.0f, 2000.0f), "nor a claimed site");
}
