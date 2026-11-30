// The bridge session (src/bridge/session.hpp): orders in, ticks, snapshots out.
// Everything the Godot extension does between the engine and the simulation is tested here, with
// no engine.

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <vector>

#include "bridge/session.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;
using namespace rts::bridge;

namespace {

void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }
bool near(float a, float b, float tolerance = 1e-4f) { return std::abs(a - b) <= tolerance; }

struct Battle {
    std::vector<int32_t> elite, mass, all;
};

Battle build_battle(Simulation& simulation) {
    simulation.start();
    test_access(simulation).enable_ai(false);
    Battle battle;
    for (int i = 0; i < 6; ++i) {
        const auto a = static_cast<int32_t>(test_access(simulation).create_unit_with_type(
            fx(-40.0f + 4.0f * i), fx(0.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
        const auto b = static_cast<int32_t>(test_access(simulation).create_unit_with_type(
            fx(40.0f - 4.0f * i), fx(0.0f), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE));
        battle.elite.push_back(a);
        battle.mass.push_back(b);
        battle.all.push_back(a);
        battle.all.push_back(b);
    }
    return battle;
}

std::vector<EntityId> as_entities(const std::vector<int32_t>& ids) {
    return std::vector<EntityId>(ids.begin(), ids.end());
}

}  // namespace

TEST(snapshot_rows_are_the_simulations_own_values_in_id_order) {
    Simulation simulation;
    const Battle battle = build_battle(simulation);
    simulation.issue_commands(as_entities(battle.elite), FactionId::ELITE_PRECISION, CommandType::MOVE, fx(0), fx(0));
    for (int tick = 0; tick < 40; ++tick) simulation.step();

    WorldSnapshot snapshot;
    capture(simulation, snapshot);
    check(snapshot.tick == 40, "stamped with the tick it describes");
    check(snapshot.size() == simulation.get_entity_list().size(), "one row per unit still in the world");
    check(snapshot.size() < battle.all.size(), "(the fight has already cost some units, so the table is shorter than the order of battle)");
    check(std::is_sorted(snapshot.ids.begin(), snapshot.ids.end()), "ascending by id");
    for (size_t row = 0; row < snapshot.size(); ++row) {
        const auto id = static_cast<EntityId>(snapshot.ids[row]);
        FactionId faction;
        check(simulation.get_unit_faction_id(id, faction) && snapshot.faction[row] == static_cast<uint8_t>(faction), "faction");
        check(snapshot.x[row] == fl(simulation.get_unit_x(id)) && snapshot.y[row] == fl(simulation.get_unit_y(id)), "position");
        check(snapshot.heading[row] == fl(simulation.get_unit_heading(id)), "heading");
        Amount current, maximum;
        check(simulation.get_unit_health(id, current, maximum), "has health");
        check(snapshot.health[row] == fl(current) && snapshot.max_health[row] == fl(maximum), "health");
        check((snapshot.flags[row] & kFlagMoving) == (simulation.has_move_target(id) ? kFlagMoving : 0), "moving flag");
        check(snapshot.approach[row * 3] == -1.0f, "a tank has no approach pose");
        check(snapshot.index_of(snapshot.ids[row]) == static_cast<int>(row), "index_of finds every row");
    }
    check(snapshot.index_of(999999) == -1, "an unknown id has no row");
    const bool some_moving = std::any_of(snapshot.flags.begin(), snapshot.flags.end(), [](uint8_t f) { return f & kFlagMoving; });
    check(some_moving, "units given an order are marked moving");
}

TEST(capturing_snapshots_every_tick_does_not_change_the_match) {
    Simulation watched, plain;
    const Battle a = build_battle(watched);
    const Battle b = build_battle(plain);
    watched.issue_commands(as_entities(a.elite), FactionId::ELITE_PRECISION, CommandType::MOVE, fx(0), fx(0));
    plain.issue_commands(as_entities(b.elite), FactionId::ELITE_PRECISION, CommandType::MOVE, fx(0), fx(0));
    SnapshotHistory buffer(watched);
    PresentedPoses poses;
    for (int tick = 0; tick < 300; ++tick) {
        watched.step();
        plain.step();
        buffer.capture();
        buffer.poses(a.all, 0.5, poses);
        check(watched.full_state_hash() == plain.full_state_hash(), "reading the world does not move it");
    }
}

TEST(poses_blend_from_the_previous_snapshot_to_the_current_one) {
    Simulation simulation;
    const Battle battle = build_battle(simulation);
    simulation.issue_commands(as_entities(battle.elite), FactionId::ELITE_PRECISION, CommandType::MOVE, fx(0), fx(0));
    SnapshotHistory buffer(simulation);
    for (int tick = 0; tick < 10; ++tick) simulation.step();
    buffer.capture();
    simulation.step();
    buffer.capture();
    check(buffer.previous().tick == 10 && buffer.current().tick == 11, "the last two ticks are kept");

    PresentedPoses at_start, at_middle, at_end;
    buffer.poses(battle.elite, 0.0, at_start);
    buffer.poses(battle.elite, 0.5, at_middle);
    buffer.poses(battle.elite, 1.0, at_end);
    bool any_moved = false;
    for (size_t k = 0; k < battle.elite.size(); ++k) {
        const int now = buffer.current().index_of(battle.elite[k]);
        const int before = buffer.previous().index_of(battle.elite[k]);
        check(now >= 0 && before >= 0, "rows in both snapshots");
        const float x0 = buffer.previous().x[before], x1 = buffer.current().x[now];
        check(near(at_start.x[k], x0) && near(at_end.x[k], x1), "fraction 0 is the past, 1 is the present");
        check(near(at_middle.x[k], (x0 + x1) * 0.5f), "half way is half way");
        any_moved = any_moved || std::abs(x1 - x0) > 1e-3f;
        check(at_middle.present[k] == 1, "present");
    }
    check(any_moved, "the units really moved between the ticks");
    check(near(static_cast<float>(at_middle.fraction), 0.5f) && at_middle.tick == 11, "stamped with tick and fraction");

    PresentedPoses clamped;
    buffer.poses(battle.elite, 7.0, clamped);
    check(near(clamped.x[0], at_end.x[0]), "a fraction past 1 is held at 1");
}

TEST(a_unit_that_jumps_or_has_no_past_is_drawn_where_it_is) {
    const Pose here{0.0f, 0.0f, 0.0f};
    const Pose near_by{10.0f, 0.0f, 0.0f};
    const Pose far_away{kSnapDistance + 1.0f, 0.0f, 0.0f};
    check(near(blend_pose(here, near_by, 0.5f).x, 5.0f), "a short move is blended");
    check(blend_pose(here, far_away, 0.0f).x == far_away.x, "a jump is not slid across the map, even at fraction 0");
    check(blend_pose(here, Pose{kSnapDistance, 0.0f, 0.0f}, 0.5f).x == kSnapDistance * 0.5f, "exactly at the limit still blends");

    Simulation simulation;
    build_battle(simulation);
    SnapshotHistory buffer(simulation);
    buffer.capture();   // the very first snapshot has no past
    PresentedPoses poses;
    const std::vector<int32_t> ids = {buffer.current().ids.front()};
    buffer.poses(ids, 0.0, poses);
    check(poses.present[0] == 1 && poses.x[0] == buffer.current().x[0], "no past: shown at the current pose");
}

TEST(headings_blend_along_the_shortest_arc) {
    const float pi = std::numbers::pi_v<float>;
    check(near(blend_angle(0.0f, 1.0f, 0.5f), 0.5f), "plain case");
    // From just under +pi to just over -pi is a small step across the seam, not a lap of the circle.
    const float across = blend_angle(pi - 0.1f, -pi + 0.1f, 0.5f);
    check(near(std::abs(across), pi, 1e-3f), "half way across the seam is the seam");
    check(near(std::abs(blend_angle(-pi + 0.1f, pi - 0.1f, 0.5f)), pi, 1e-3f), "and the other way round");
    check(near(blend_angle(0.2f, 0.2f, 0.7f), 0.2f), "no turn, no change");
    check(near(blend_angle(0.0f, 3.0f * pi, 1.0f), pi, 1e-3f) || near(blend_angle(0.0f, 3.0f * pi, 1.0f), -pi, 1e-3f),
          "a whole extra lap is not turned");
}

TEST(snapshot_changes_accumulate_until_taken) {
    Simulation simulation;
    const Battle battle = build_battle(simulation);
    SnapshotHistory buffer(simulation);
    buffer.capture();
    auto first = buffer.take_added();
    std::vector<int32_t> expected = battle.all;
    std::sort(expected.begin(), expected.end());
    check(first == expected, "the first capture reports every unit as new");
    check(buffer.take_added().empty() && buffer.take_removed().empty(), "taking clears the list");

    // Two ticks with a unit made in the first and another destroyed in the second, one take.
    const auto fresh = static_cast<int32_t>(test_access(simulation).create_unit_with_type(
        fx(0.0f), fx(20.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
    simulation.step();
    buffer.capture();
    test_access(simulation).destroy_unit(static_cast<EntityId>(battle.mass.front()));
    simulation.step();
    buffer.capture();
    check(buffer.take_added() == std::vector<int32_t>{fresh}, "a skipped frame loses no arrival");
    check(buffer.take_removed() == std::vector<int32_t>{battle.mass.front()}, "or departure");

    // Made between ticks, with no tick run: refresh() notices the new entity on its own, once.
    const auto between = static_cast<int32_t>(test_access(simulation).create_unit_with_type(
        fx(10.0f), fx(10.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
    buffer.refresh();
    check(buffer.take_added() == std::vector<int32_t>{between}, "an entity made between ticks is reported without a tick");
    buffer.refresh();
    check(buffer.take_added().empty(), "and only once");

    // Born and gone before anyone asked: it is not reported as new, but its going is reported.
    const auto brief = static_cast<int32_t>(test_access(simulation).create_unit_with_type(
        fx(0.0f), fx(-20.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
    simulation.step();
    buffer.capture();
    test_access(simulation).destroy_unit(static_cast<EntityId>(brief));
    simulation.step();
    buffer.capture();
    const auto added = buffer.take_added();
    check(std::find(added.begin(), added.end(), brief) == added.end(), "never reported as new");
    const auto removed = buffer.take_removed();
    check(std::find(removed.begin(), removed.end(), brief) != removed.end(), "but its going is");
}

TEST(poses_for_unknown_and_brand_new_ids_are_answered_honestly) {
    Simulation simulation;
    const Battle battle = build_battle(simulation);
    SnapshotHistory buffer(simulation);
    simulation.step();
    buffer.capture();
    const auto made_after = static_cast<int32_t>(test_access(simulation).create_unit_with_type(
        fx(5.0f), fx(7.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
    PresentedPoses poses;
    const std::vector<int32_t> ids = {battle.all.front(), made_after, 424242, 0, -5};
    buffer.poses(ids, 0.5, poses);
    check(poses.present[0] == 1, "a known unit");
    check(poses.present[1] == 1 && near(poses.x[1], 5.0f) && near(poses.y[1], 7.0f),
          "a unit made since the last capture is already in the answer");
    check(poses.present[2] == 0 && poses.present[3] == 0 && poses.present[4] == 0, "nonsense ids are not present");
    check(poses.approach[2 * 3] == -1.0f, "and have no approach pose");
}

TEST(a_session_runs_ticks_snapshots_them_and_starts_clean_for_a_new_match) {
    Simulation simulation;
    const Battle battle = build_battle(simulation);
    Session session(simulation);
    const FrameResult none = session.advance(0.010);
    check(none.ticks == 0 && none.tick == 0 && near(static_cast<float>(none.fraction), 0.2f), "10 ms is a fifth of a tick");
    check(session.snapshots().current().size() == 0, "no tick, no snapshot");
    const FrameResult some = session.advance(0.120);
    check(some.ticks == 2 && some.tick == 2, "130 ms in all is two ticks");
    check(session.snapshots().current().tick == 2 && session.snapshots().current().size() == battle.all.size(),
          "a snapshot of the latest tick");
    check(session.clock().set_speed(1.5), "speed is the clock's");

    session.new_match();
    check(session.clock().speed() == 1.0 && session.clock().fraction() == 0.0, "a new match: normal speed, no half tick");
    check(session.snapshots().current().size() == 0 && session.snapshots().take_added().empty(), "no old snapshots");
}

TEST(submit_command_queues_an_order_that_only_the_next_tick_applies) {
    Simulation simulation;
    const Battle battle = build_battle(simulation);
    Session session(simulation);
    const int32_t unit = battle.elite.front();
    const auto id = static_cast<EntityId>(unit);
    const float x0 = fl(simulation.get_unit_x(id));

    const std::vector<int32_t> units = {unit};
    check(session.submit_command(0, static_cast<uint8_t>(CommandType::MOVE), units, 20.0, 0.0, 0) == 1, "accepted for one unit");
    check(fl(simulation.get_unit_x(id)) == x0 && !simulation.has_move_target(id), "nothing changes until a tick applies it");
    session.advance(0.05);
    check(simulation.has_move_target(id), "the tick applied it");
    for (int i = 0; i < 20; ++i) session.advance(0.05);
    check(fl(simulation.get_unit_x(id)) > x0, "and the unit moves");

    // The simulation, not the bridge, decides an order is not allowed: another side's unit.
    const std::vector<int32_t> theirs = {battle.mass.front()};
    check(session.submit_command(0, static_cast<uint8_t>(CommandType::MOVE), theirs, 0.0, 0.0, 0) == 0,
          "an order for another side's unit is refused by the simulation");
}

TEST(submit_command_refuses_nonsense_before_it_reaches_the_simulation) {
    Simulation simulation;
    const Battle battle = build_battle(simulation);
    Session session(simulation);
    const std::vector<int32_t> good = {battle.elite.front()};
    const uint8_t move = static_cast<uint8_t>(CommandType::MOVE);
    check(session.submit_command(3, move, good, 0, 0, 0) == 0, "a player that does not exist");
    check(session.submit_command(0, move, {}, 0, 0, 0) == 0, "no units");
    check(session.submit_command(0, move, std::vector<int32_t>{0}, 0, 0, 0) == 0, "an id of zero");
    check(session.submit_command(0, move, std::vector<int32_t>{battle.elite.front(), -1}, 0, 0, 0) == 0, "one bad id spoils the order");
    check(session.submit_command(0, move, good, std::numeric_limits<double>::quiet_NaN(), 0, 0) == 0, "a position that is NaN");
    check(session.submit_command(0, move, good, 0, std::numeric_limits<double>::infinity(), 0) == 0, "a position that is infinite");
    check(session.submit_command(0, 250, good, 0, 0, 0) == 0, "a command type that does not exist is refused by the simulation");
    check(simulation.command_log().empty(), "none of them reached the log");
}
