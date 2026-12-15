#include "shells.hpp"
#include "drive.hpp"
#include "bridge/orders.hpp"
#include "test_framework.hpp"
#include "simulation/simulation.hpp"
#include "simulation/movement_tuning.hpp"
#include <cmath>
#include <limits>
#include <numbers>
#include <iostream>
#include <set>
#include <string>
#include "ecs/components/faction.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/harvester.hpp"
#include "ecs/components/resources.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"
#include "units/unit_groups.hpp"

using namespace rts;
namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }
InputCommand move(EntityId id, uint32_t tick = 1) {
    InputCommand c{}; c.entity_id = id; c.tick_id = tick;
    c.cmd_type = static_cast<uint8_t>(CommandType::MOVE); c.target_x = -1000;
    return c;
}

struct MovementMetrics {
    bool arrived = false;
    int arrival_tick = -1;
    int negative_alignment_ticks = 0;
    int reverse_transitions = 0;
    float maximum_distance = 0.0f;
    float path_length = 0.0f;
};

std::string metrics_text(const MovementMetrics& metrics) {
    return " arrival=" + std::to_string(metrics.arrived) +
        " tick=" + std::to_string(metrics.arrival_tick) +
        " negative=" + std::to_string(metrics.negative_alignment_ticks) +
        " max_distance=" + std::to_string(metrics.maximum_distance) +
        " path=" + std::to_string(metrics.path_length) +
        " reversals=" + std::to_string(metrics.reverse_transitions);
}

// The route, a landing pose and a vehicle's wear as the floats these tests reason in.
bool float_route(const Simulation& simulation, EntityId unit, std::vector<std::pair<float, float>>& out) {
    std::vector<std::pair<Fixed, Fixed>> places;
    const bool moving = simulation.get_unit_route(unit, places);
    out = fl(places);
    return moving;
}
bool float_pose(const Simulation& simulation, EntityId unit, float& altitude, float& pitch, float& bank) {
    Fixed height;
    mow::sim::Angle nose, wing;
    if (!simulation.get_aircraft_approach_pose(unit, height, nose, wing)) return false;
    altitude = fl(height);
    pitch = fl(nose);
    bank = fl(wing);
    return true;
}
bool float_wear(const Simulation& simulation, EntityId unit, float& wear, float& distance, float& speed) {
    Amount worn;
    Fixed driven, multiplier;
    if (!simulation.get_unit_off_road_state(unit, worn, driven, multiplier)) return false;
    wear = fl(worn);
    distance = fl(driven);
    speed = fl(multiplier);
    return true;
}

MovementMetrics run_ground_maneuver(Simulation& simulation, EntityId id, float target_x,
                                    float target_y, int maximum_ticks, int retask_tick = -1,
                                    float retask_x = 0.0f, float retask_y = 0.0f,
                                    FactionId faction = FactionId::INDUSTRIAL_EXPERIMENTAL) {
    MovementMetrics metrics;
    float active_target_x = target_x;
    float active_target_y = target_y;
    float previous_x = fl(simulation.get_unit_x(id));
    float previous_y = fl(simulation.get_unit_y(id));
    float previous_speed = 0.0f;
    bool had_signed_speed = false;
    if (simulation.issue_move_commands({id}, faction,
                                       fx(target_x), fx(target_y), fx(3.0f)) != 1) {
        throw std::runtime_error("ground maneuver command was rejected");
    }
    for (int tick = 0; tick < maximum_ticks; ++tick) {
        if (tick == retask_tick) {
            active_target_x = retask_x;
            active_target_y = retask_y;
            if (simulation.issue_move_commands({id}, faction,
                                               fx(retask_x), fx(retask_y), fx(3.0f)) != 1) {
                throw std::runtime_error("ground maneuver retask was rejected");
            }
        }
        simulation.step();
        const float x = fl(simulation.get_unit_x(id));
        const float y = fl(simulation.get_unit_y(id));
        const float dx = active_target_x - x;
        const float dy = active_target_y - y;
        const float distance = std::hypot(dx, dy);
        const auto* velocity = test_access(simulation).component_manager().get_component<Velocity>(id);
        const auto* steering = test_access(simulation).component_manager().get_component<GroundSteering>(id);
        const auto* unit_data = test_access(simulation).component_manager().get_component<UnitData>(id);
        if (!velocity || !steering || !std::isfinite(x) || !std::isfinite(y)) {
            throw std::runtime_error("ground maneuver produced non-finite state");
        }
        if (!unit_data || fl(steering->current_speed) > fl(unit_data->speed) + 0.001f ||
            fl(steering->current_speed) < -fl(steering->max_reverse_speed) - 0.001f) {
            throw std::runtime_error("ground maneuver exceeded its authored speed limits");
        }
        const float velocity_length = std::hypot(fl(velocity->x), fl(velocity->y));
        if (velocity_length > 0.0001f && distance > 0.0001f &&
            (fl(velocity->x) * dx + fl(velocity->y) * dy) / (velocity_length * distance) < 0.0f) {
            ++metrics.negative_alignment_ticks;
        }
        if (std::abs(fl(steering->current_speed)) > 0.01f) {
            if (had_signed_speed && fl(steering->current_speed) * previous_speed < 0.0f) {
                ++metrics.reverse_transitions;
            }
            previous_speed = fl(steering->current_speed);
            had_signed_speed = true;
        }
        metrics.maximum_distance = std::max(metrics.maximum_distance, distance);
        metrics.path_length += std::hypot(x - previous_x, y - previous_y);
        previous_x = x;
        previous_y = y;
        if (distance <= fl(movement::tuning().arrival_radius) && std::abs(fl(steering->current_speed)) < 0.0001f) {
            metrics.arrived = true;
            metrics.arrival_tick = tick;
            return metrics;
        }
    }
    return metrics;
}
}
TEST(commands_reject_identity_type_tick_and_duplicates) {
    Simulation s; s.start();
    auto id = test_access(s).create_unit(fx(0), fx(0)).id;
    auto c = move(id);
    c.player_id = 1;
    check(s.submit_commands({c}) == 0, "foreign unit rejected");
    c.player_id = 0; c.cmd_type = 255;
    check(s.submit_commands({c}) == 0, "unknown command rejected");
    c = move(id, 0); check(s.submit_commands({c}) == 0, "stale command rejected");
    c = move(id, 2); check(s.submit_commands({c}) == 0, "future command rejected");
    c = move(id); check(s.submit_commands({c, c}) == 0, "duplicate batch rejected atomically");
    check(test_access(s).command_manager().local_command_count() == 0, "rejections do not mutate queue");
    check(s.submit_commands({c}) == 1, "next-tick owner command accepted");
    s.step();
    check(fl(s.get_unit_x(id)) < 0, "signed target moves unit west");
}
TEST(commands_reject_invalid_positions_and_capacity) {
    Simulation s; s.start(); auto id = test_access(s).create_unit(fx(0), fx(0)).id;
    // As the engine gives it: a number that is none is refused at the edge, one outside the map inside.
    for (const double x : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), 100000.0, 200.0})
        check(bridge::issue_move(s, {id}, FactionId::ELITE_PRECISION, x, 0.0, 3.0, false) == 0,
              "invalid/outside coordinate rejected before narrowing");
    test_access(s).pathfinding().set_cell(test_access(s).pathfinding().to_grid_x(Fixed::from_int(10)), test_access(s).pathfinding().to_grid_y(Fixed::zero()), false);
    check(s.issue_move_commands({id}, FactionId::ELITE_PRECISION, fx(10), fx(0), fx(3)) == 0, "blocked target rejected");
    check(s.issue_move_commands({id}, FactionId::ELITE_PRECISION, fx(0), fx(0), fx(-1)) == 0, "negative spacing rejected");
    auto c = move(id);
    while (test_access(s).command_manager().inject_local_command(c)) {}
    const auto count = test_access(s).command_manager().local_command_count();
    check(s.submit_commands({c}) == 0, "full queue rejects batch");
    check(test_access(s).command_manager().local_command_count() == count, "capacity rejection is atomic");
}
TEST(commands_revalidate_at_execution_and_clear_on_reset) {
    Simulation s; s.start(); auto id = test_access(s).create_unit(fx(0), fx(0)).id;
    check(s.submit_commands({move(id)}) == 1, "queue valid command");
    test_access(s).set_unit_faction(id, FactionId::MASS_WARFARE);
    s.step();
    check(fl(s.get_unit_x(id)) == 0, "ownership changes invalidate queued command");
    auto injected = move(id, 99); injected.player_id = 1;
    test_access(s).command_manager().inject_local_command(injected);
    s.step();
    check(fl(s.get_unit_x(id)) == 0, "raw injection cannot bypass execution tick check");
    injected.tick_id = s.simulation_tick() + 1;
    test_access(s).command_manager().inject_local_command(injected);
    s.reset();
    auto replacement = test_access(s).create_unit(fx(0), fx(0)).id;
    s.step();
    check(test_access(s).command_manager().local_command_count() == 0 && fl(s.get_unit_x(replacement)) == 0, "rematch discards old commands before ID reuse");
}
TEST(commands_formation_and_stop_behavior) {
    Simulation s; s.start();
    check(test_access(s).pathfinding().has_line_of_sight(Fixed::zero(), Fixed::from_int(2), Fixed::from_int(12), Fixed::zero()),
          "boundary endpoint has line of sight on empty map");
    auto a = test_access(s).create_unit(fx(0), fx(0)).id, b = test_access(s).create_unit(fx(0), fx(2)).id;
    check(s.issue_move_commands({a,b}, FactionId::ELITE_PRECISION, fx(10), fx(0), fx(4)) == 2, "formation accepted");
    for (int i = 0; i < 30; ++i) s.step();
    if (!(std::abs(fl(s.get_unit_x(a)) - 8) <= fl(movement::tuning().arrival_radius) &&
          std::abs(fl(s.get_unit_x(b)) - 12) <= fl(movement::tuning().arrival_radius)))
        throw std::runtime_error("formation positions: " + std::to_string(fl(s.get_unit_x(a))) + ", " + std::to_string(fl(s.get_unit_x(b))));
    check(s.issue_move_commands({a}, FactionId::ELITE_PRECISION, fx(40), fx(0), fx(3)) == 1, "second order accepted");
    s.step();
    check(s.issue_stop_commands({a}, FactionId::ELITE_PRECISION) == 1, "stop accepted");
    s.step(); const float x = fl(s.get_unit_x(a));
    frame_ms(s, 200);
    check(fl(s.get_unit_x(a)) == x, "stop cancels persistent movement");
}
TEST(commands_queued_waypoints_visit_in_order) {
    Simulation s; s.start();
    const auto id = test_access(s).create_unit(fx(0), fx(0)).id;
    const std::pair<float, float> stops[3] = {{12, 0}, {12, 12}, {0, 12}};
    // A plain order first, then two Shift-queued waypoints.
    check(s.issue_move_commands({id}, FactionId::ELITE_PRECISION, fx(stops[0].first), fx(stops[0].second), fx(3)) == 1,
          "first waypoint accepted");
    check(s.issue_move_commands({id}, FactionId::ELITE_PRECISION, fx(stops[1].first), fx(stops[1].second), fx(3), true) == 1,
          "second waypoint queued");
    check(s.issue_move_commands({id}, FactionId::ELITE_PRECISION, fx(stops[2].first), fx(stops[2].second), fx(3), true) == 1,
          "third waypoint queued");
    s.step();
    const auto waypoints = fl(s.get_unit_waypoints(id));
    check(waypoints.size() == 3, "unit holds three waypoints");
    for (std::size_t index = 0; index < 3; ++index)
        check(std::abs(waypoints[index].first - stops[index].first) < 0.01f &&
              std::abs(waypoints[index].second - stops[index].second) < 0.01f, "waypoints kept in issue order");
    check(s.queued_waypoint_count(id) == 2, "two waypoints wait behind the current one");
    std::vector<std::pair<float, float>> route;
    check(float_route(s, id, route) && route.size() >= 4, "route covers every queued leg");
    check(std::abs(route.back().first - stops[2].first) < 0.01f &&
          std::abs(route.back().second - stops[2].second) < 0.01f, "route ends at the last waypoint");

    int visited[3] = {-1, -1, -1};
    for (int tick = 0; tick < 600 && s.has_move_target(id); ++tick) {
        s.step();
        for (int index = 0; index < 3; ++index) {
            const float dx = fl(s.get_unit_x(id)) - stops[index].first;
            const float dy = fl(s.get_unit_y(id)) - stops[index].second;
            if (visited[index] < 0 && std::sqrt(dx * dx + dy * dy) <= fl(movement::tuning().arrival_radius) + 0.05f)
                visited[index] = tick;
        }
    }
    check(!s.has_move_target(id) && s.queued_waypoint_count(id) == 0, "unit finishes the whole queue");
    if (!(visited[0] >= 0 && visited[0] < visited[1] && visited[1] < visited[2]))
        throw std::runtime_error("waypoint visit ticks out of order: " + std::to_string(visited[0]) + ", " +
                                 std::to_string(visited[1]) + ", " + std::to_string(visited[2]));
    check(fl(s.get_unit_waypoints(id)).empty(), "an idle unit has no waypoints");
}
TEST(commands_plain_move_replaces_queue_and_stop_clears_it) {
    Simulation s; s.start();
    const auto id = test_access(s).create_unit(fx(0), fx(0)).id;
    check(s.issue_move_commands({id}, FactionId::ELITE_PRECISION, fx(30), fx(0), fx(3), true) == 1,
          "queued order on an idle unit starts at once");
    s.step();
    check(s.has_move_target(id) && s.queued_waypoint_count(id) == 0, "idle unit drives its first queued waypoint");
    check(s.issue_move_commands({id}, FactionId::ELITE_PRECISION, fx(30), fx(30), fx(3), true) == 1 &&
          s.issue_move_commands({id}, FactionId::ELITE_PRECISION, fx(0), fx(30), fx(3), true) == 1, "two more waypoints queued");
    s.step();
    check(fl(s.get_unit_waypoints(id)).size() == 3, "three waypoints held");
    check(s.issue_move_commands({id}, FactionId::ELITE_PRECISION, fx(-20), fx(0), fx(3)) == 1, "plain move accepted");
    s.step();
    const auto replaced = fl(s.get_unit_waypoints(id));
    check(replaced.size() == 1 && std::abs(replaced[0].first + 20) < 0.01f, "plain move replaces the whole queue");
    check(s.issue_move_commands({id}, FactionId::ELITE_PRECISION, fx(-20), fx(20), fx(3), true) == 1 &&
          s.issue_move_commands({id}, FactionId::ELITE_PRECISION, fx(20), fx(20), fx(3), true) == 1, "queue rebuilt");
    s.step();
    check(fl(s.get_unit_waypoints(id)).size() == 3, "three waypoints before stop");
    check(s.issue_stop_commands({id}, FactionId::ELITE_PRECISION) == 1, "stop accepted");
    s.step();
    check(!s.has_move_target(id) && s.queued_waypoint_count(id) == 0 && fl(s.get_unit_waypoints(id)).empty(),
          "stop clears the current order and every queued waypoint");
    const float x = fl(s.get_unit_x(id)), y = fl(s.get_unit_y(id));
    for (int tick = 0; tick < 100; ++tick) s.step();
    check(fl(s.get_unit_x(id)) == x && fl(s.get_unit_y(id)) == y, "a stopped unit does not resume a cleared waypoint");
    for (int index = 0; index < static_cast<int>(Simulation::MAX_MOVE_WAYPOINTS) + 4; ++index) {
        s.issue_move_commands({id}, FactionId::ELITE_PRECISION, fx(static_cast<float>(index % 2 ? 20 : -20)),
                              fx(static_cast<float>(index % 3)), fx(3), true);
    }
    check(fl(s.get_unit_waypoints(id)).size() <= Simulation::MAX_MOVE_WAYPOINTS, "queue length is capped");
}
TEST(commands_typed_units_remain_idle_until_ordered) {
    Simulation s; s.start();
    const int id = test_access(s).create_unit_with_type(fx(17), fx(-9), UnitType::ELITE_MAIN_BATTLE_TANK,
                                           FactionId::ELITE_PRECISION);
    check(id >= 0, "typed unit spawns");
    frame_ms(s, 500);
    check(fl(s.get_unit_x(id)) == 17 && fl(s.get_unit_y(id)) == -9,
          "newly spawned typed units do not drift without an order");
    check(s.issue_move_commands({static_cast<EntityId>(id)}, FactionId::ELITE_PRECISION,
                                fx(27), fx(-9), fx(3)) == 1,
          "typed unit accepts move order");
    frame_ms(s, 500);
    check(fl(s.get_unit_x(id)) > 17,
          "typed unit moves after a valid order");
}

TEST(commands_typed_ground_units_steer_on_flow_field_detours) {
    Simulation s; s.start();
    const int id = test_access(s).create_unit_with_type(fx(0), fx(0), UnitType::ELITE_MAIN_BATTLE_TANK,
                                           FactionId::ELITE_PRECISION);
    test_access(s).pathfinding().set_cell(test_access(s).pathfinding().to_grid_x(Fixed::from_int(5)), test_access(s).pathfinding().to_grid_y(Fixed::zero()), false);
    check(s.issue_move_commands({static_cast<EntityId>(id)}, FactionId::ELITE_PRECISION, fx(10), fx(0), fx(3)) == 1,
          "typed ground unit accepts a detour order");
    s.step();
    const auto* steering = test_access(s).component_manager().get_component<GroundSteering>(static_cast<EntityId>(id));
    check(steering && fl(steering->current_speed) >= 0.0f && fl(steering->current_speed) < 3.5f &&
              std::abs(fl(steering->heading)) > 0.001f,
          "flow-field detours turn through bounded ground steering rather than instant strafing");
}

TEST(commands_wheeled_units_reverse_before_center_axis_spinning) {
    Simulation s; s.start();
    const int id = test_access(s).create_unit_with_type(fx(0), fx(0), UnitType::INDUSTRIAL_ENGINEERING,
                                           FactionId::INDUSTRIAL_EXPERIMENTAL);
    check(s.issue_move_commands({static_cast<EntityId>(id)}, FactionId::INDUSTRIAL_EXPERIMENTAL, fx(0), fx(-20), fx(3)) == 1,
          "wheeled engineering unit accepts a destination directly behind its initial heading");
    frame_ms(s, 250);
    const auto* steering = test_access(s).component_manager().get_component<GroundSteering>(static_cast<EntityId>(id));
    check(steering && fl(steering->current_speed) < 0.0f && std::abs(fl(steering->heading)) < 0.01f,
          "wheeled unit chooses reverse travel instead of spinning in place toward a rear destination");
    check(fl(s.get_unit_y(id)) < 0.0f,
          "wheeled unit begins a reverse maneuver toward its rear destination");
}

TEST(commands_engineering_vehicle_converges_on_off_axis_and_retasked_orders) {
    constexpr float kPi = std::numbers::pi_v<float>;
    const auto exercise = [&](float initial_heading, float target_x, float target_y,
                              int retask_tick = -1, float retask_x = 0.0f, float retask_y = 0.0f,
                              int maximum_ticks = 650, float maneuver_turn_rate = -1.0f) {
        Simulation simulation;
        simulation.start();
        const auto id = static_cast<EntityId>(test_access(simulation).create_unit_with_type(
            fx(0.0f), fx(0.0f), UnitType::INDUSTRIAL_ENGINEERING, FactionId::INDUSTRIAL_EXPERIMENTAL));
        auto* steering = test_access(simulation).component_manager().get_component<GroundSteering>(id);
        check(id != INVALID_ENTITY && steering, "engineering vehicle spawns with ground steering");
        steering->heading = fx_angle(initial_heading);
        if (maneuver_turn_rate >= 0.0f) steering->maneuver_turn_rate = fx(maneuver_turn_rate);
        return run_ground_maneuver(simulation, id, target_x, target_y, maximum_ticks, retask_tick, retask_x, retask_y);
    };

    // A destination 16 m square to the hull: without low-speed maneuver
    // authority the engineer orbits it; with it, it arrives. (At the realistic
    // 8 m/s chassis speed a 25 m target is reachable on the turning radius
    // alone, so the control uses a tighter one.)
    const auto radius_only = exercise(0.0f, 16.0f, 0.0f, -1, 0.0f, 0.0f, 300, 0.0f);
    const auto tight_corrected = exercise(0.0f, 16.0f, 0.0f, -1, 0.0f, 0.0f, 300);
    check(!radius_only.arrived,
          "radius-only low-speed steering reproduces the engineer's non-convergent 90-degree maneuver");
    check(tight_corrected.arrived,
          ("maneuver authority lets the engineer reach the same tight 90-degree destination:" +
           metrics_text(tight_corrected)).c_str());
    const auto perpendicular = exercise(0.0f, 25.0f, 0.0f);
    check(perpendicular.arrived && perpendicular.arrival_tick < 340 &&
              perpendicular.negative_alignment_ticks < 120 && perpendicular.path_length < 45.0f,
          ("engineering vehicle promptly converges on a 90-degree move without a giant arc:" +
           metrics_text(perpendicular)).c_str());

    const auto rear = exercise(0.0f, 0.0f, -25.0f);
    check(rear.arrived && rear.arrival_tick < 560 && rear.reverse_transitions == 0,
          ("engineering vehicle reverses stably to a directly-behind destination:" +
           metrics_text(rear)).c_str());

    const auto short_off_axis = exercise(kPi * 0.5f, 0.0f, 5.0f);
    check(short_off_axis.arrived && short_off_axis.arrival_tick < 340 && short_off_axis.path_length < 12.0f,
          ("engineering vehicle reaches a short off-axis order without orbiting:" +
           metrics_text(short_off_axis)).c_str());

    const auto retasked = exercise(0.0f, 0.0f, 25.0f, 40, -18.0f, -18.0f);
    check(retasked.arrived && retasked.arrival_tick < 620 && retasked.path_length < 65.0f,
          ("engineering vehicle converges after a mid-turn retask:" +
           metrics_text(retasked)).c_str());
    std::cout << "ENGINEER_STEERING_METRICS radius_only_90=" << metrics_text(radius_only)
              << " corrected_90=" << metrics_text(perpendicular)
              << " rear=" << metrics_text(rear)
              << " short=" << metrics_text(short_off_axis)
              << " retask=" << metrics_text(retasked) << "\n";

    for (const float heading : {0.0f, kPi * 0.5f, kPi, -kPi * 0.5f}) {
        const auto metrics = exercise(heading, 20.0f, 0.0f);
        check(metrics.arrived && metrics.arrival_tick < 520,
              "engineering vehicle converges from each cardinal initial heading");
    }
}

TEST(commands_ground_steering_profiles_remain_distinct_after_low_speed_maneuvers) {
    struct Case { UnitType type; FactionId faction; float target_x; float target_y; };
    for (const auto& test_case : {
             Case{UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION, 20.0f, 0.0f},
             Case{UnitType::INDUSTRIAL_MBT, FactionId::INDUSTRIAL_EXPERIMENTAL, 20.0f, 0.0f},
             Case{UnitType::INDUSTRIAL_MISSILE_PLATFORM, FactionId::INDUSTRIAL_EXPERIMENTAL, 20.0f, 0.0f},
             Case{UnitType::MASS_ASSAULT_VEHICLE, FactionId::MASS_WARFARE, 20.0f, 0.0f},
         }) {
        Simulation simulation;
        simulation.start();
        const auto id = static_cast<EntityId>(test_access(simulation).create_unit_with_type(
            fx(0.0f), fx(0.0f), test_case.type, test_case.faction));
        check(id != INVALID_ENTITY, "representative ground vehicle spawns");
        const auto metrics = run_ground_maneuver(simulation, id, test_case.target_x, test_case.target_y,
                                                  360, -1, 0.0f, 0.0f, test_case.faction);
        check(metrics.arrived && metrics.path_length < 45.0f,
              "representative ground vehicle keeps convergent steering");
    }
}

TEST(commands_ground_vehicle_profiles_are_authored_per_prototype) {
    const auto& prototypes = get_unit_prototypes();
    const auto mbt = prototypes.find(UnitType::ELITE_MAIN_BATTLE_TANK);
    const auto engineer = prototypes.find(UnitType::INDUSTRIAL_ENGINEERING);
    check(mbt != prototypes.end() && engineer != prototypes.end() &&
              mbt->second.steering_can_pivot_turn && !engineer->second.steering_can_pivot_turn &&
              mbt->second.steering_minimum_turn_radius < engineer->second.steering_minimum_turn_radius,
          "ground chassis steering profiles are authored per prototype rather than inferred from unit type");
}

TEST(control_point_battle_contests_captures_holds_and_resets_natively) {
    Simulation s;
    s.start();
    check(test_access(s).begin_control_point_battle({{fx(0.0f), fx(0.0f), fx(12.0f)}}, FactionId::ELITE_PRECISION,
                                       FactionId::MASS_WARFARE, 4),
          "control point battle accepts one bounded objective");
    const int player = test_access(s).create_unit_with_type(fx(0.0f), fx(0.0f), UnitType::ELITE_MAIN_BATTLE_TANK,
                                               FactionId::ELITE_PRECISION);
    const int enemy = test_access(s).create_unit_with_type(fx(0.0f), fx(0.0f), UnitType::MASS_SWARM_TANK,
                                              FactionId::MASS_WARFARE);
    check(player > 0 && enemy > 0, "opposing ground units spawn at objective");
    s.step();
    check(s.control_point_battle().points().front().state == ControlPointState::CONTESTED,
          "enemy presence prevents immediate player capture");

    test_access(s).destroy_unit(static_cast<EntityId>(enemy));
    for (int tick = 0; tick < 110; ++tick) s.step();
    check(s.control_point_battle().points().front().state == ControlPointState::FRIENDLY,
          "remaining eligible ground unit captures the point through native progress");
    check(s.control_point_battle().result() == ControlPointBattleResult::VICTORY,
          "holding a captured point completes the native match result");

    s.reset();
    check(s.control_point_battle().result() == ControlPointBattleResult::INACTIVE &&
              s.control_point_battle().points().empty(),
          "simulation reset returns the tactical objective to a clean match state");
}

TEST(reinforcement_delivery_deducts_once_rejects_invalid_and_spawns_on_completion) {
    Simulation s; s.start();
    test_access(s).create_faction_base(FactionId::ELITE_PRECISION, fx(0.0f), fx(0.0f));
    test_access(s).set_reinforcement_resources(FactionId::ELITE_PRECISION, fx_amount(600.0f), fx_amount(400.0f));
    check(!test_access(s).configure_reinforcement_delivery(fx(20.0f), fx(0.0f), fx(20.0f), FactionId::ELITE_PRECISION), "delivery rejects configuration before an airfield is active");
    test_access(s).territorial_control_manager().add_installation(
        fx(20.0f), fx(0.0f), InstallationType::AIRFIELD, FactionId::ELITE_PRECISION);
    check(test_access(s).configure_reinforcement_delivery(fx(-999.0f), fx(0.0f), fx(20.0f), FactionId::ELITE_PRECISION), "delivery configures against the active airfield");
    check(s.reinforcement_delivery().state() == ReinforcementDeliveryState::SELECTED,
          "a single airfield is selected automatically without a terrain click");
    const auto line = test_access(s).production_manager().faction_line(FactionId::ELITE_PRECISION);
    const Amount material_before = test_access(s).production_manager().storages().at(line).metal_storage;
    test_access(s).territorial_control_manager().add_installation(
        fx(2000.0f), fx(0.0f), InstallationType::AIRFIELD, FactionId::ELITE_PRECISION);
    check(test_access(s).configure_reinforcement_delivery(fx(0.0f), fx(0.0f), fx(20.0f), FactionId::ELITE_PRECISION), "delivery accepts multiple active airfields");
    check(s.reinforcement_delivery().state() == ReinforcementDeliveryState::READY,
          "multiple airfields require an explicit airfield selection");
    check(!test_access(s).select_reinforcement_delivery_zone(FactionId::ELITE_PRECISION, fx(5000.0f), fx(0.0f)), "non-airfield map click is rejected");
    check(test_access(s).production_manager().storages().at(line).metal_storage == material_before, "invalid airfield selection spends nothing");
    check(test_access(s).select_reinforcement_delivery_zone(FactionId::ELITE_PRECISION, fx(2000.0f), fx(0.0f)), "clicked active airfield selects delivery anchor");
    check(test_access(s).request_reinforcement_delivery(FactionId::ELITE_PRECISION), "funded request accepted once");
    check(test_access(s).production_manager().storages().at(line).metal_storage == material_before - Amount::from_int(260), "successful request deducts exact material once");
    check(!test_access(s).request_reinforcement_delivery(FactionId::ELITE_PRECISION), "duplicate request rejected while incoming");
    for (int tick = 0; tick < 80; ++tick) s.step();
    check(s.reinforcement_delivery().state() == ReinforcementDeliveryState::COMPLETED && s.entity_count() >= 2, "completion creates the native reinforcement unit");
    s.reset();
    check(s.reinforcement_delivery().state() == ReinforcementDeliveryState::INACTIVE, "reset clears delivery state");
}

TEST(commands_ground_vehicles_brake_inside_arrival_radius_without_snapping) {
    Simulation s; s.start();
    const int id = test_access(s).create_unit_with_type(fx(0), fx(0), UnitType::ELITE_MAIN_BATTLE_TANK,
                                           FactionId::ELITE_PRECISION);
    check(id >= 0, "ground tank spawns");
    check(s.issue_move_commands({static_cast<EntityId>(id)}, FactionId::ELITE_PRECISION,
                                fx(8.0f), fx(0.0f), fx(3.0f)) == 1,
          "ground tank accepts a valid move order");
    s.step(); // Commands enter the deterministic queue for the next tick.
    s.step();
    const float first_step = std::hypot(fl(s.get_unit_x(id)), fl(s.get_unit_y(id)));
    check(first_step > 0.0f && first_step < 8.0f,
          "vehicle begins kinematic travel instead of snapping to its destination");
    for (int tick = 0; tick < 240; ++tick) s.step();
    const float settled_x = fl(s.get_unit_x(id));
    const auto* steering = test_access(s).component_manager().get_component<GroundSteering>(static_cast<EntityId>(id));
    check(std::abs(8.0f - settled_x) <= fl(movement::tuning().arrival_radius) && steering &&
              std::abs(fl(steering->current_speed)) < 0.0001f,
          "vehicle settles inside the documented arrival radius at zero speed");
    frame_ms(s, 250);
    check(std::abs(fl(s.get_unit_x(id)) - settled_x) < 0.0001f,
          "settled vehicle does not endlessly jitter after arrival");
}

TEST(commands_wheeled_tank_turns_while_advancing_not_by_pivoting) {
    Simulation s; s.start();
    const int id = test_access(s).create_unit_with_type(fx(0), fx(0), UnitType::INDUSTRIAL_MBT,
                                           FactionId::INDUSTRIAL_EXPERIMENTAL);
    check(id >= 0, "wheeled tank spawns");
    check(s.issue_move_commands({static_cast<EntityId>(id)}, FactionId::INDUSTRIAL_EXPERIMENTAL,
                                fx(30.0f), fx(0.0f), fx(3.0f)) == 1,
          "wheeled tank accepts a lateral move order");
    s.step(); // Queue command.
    s.step(); // Begin the turn arc.
    const auto* steering = test_access(s).component_manager().get_component<GroundSteering>(static_cast<EntityId>(id));
    check(steering && !steering->can_pivot_turn && std::abs(fl(steering->heading)) > 0.0001f &&
              std::hypot(fl(s.get_unit_x(id)), fl(s.get_unit_y(id))) > 0.0001f,
          "wheeled tank changes heading only while advancing through its turn arc");
}

TEST(theater_spawn_rules_keep_ground_units_out_of_water) {
    Simulation s;
    test_access(s).configure_world_size(fx(40000.0f), fx(40000.0f));
    test_access(s).configure_theater_landmasses(fx(-12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f),
                                   fx(12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f));
    s.start();
    check(test_access(s).create_unit_with_type(fx(0.0f), fx(0.0f), UnitType::ELITE_MAIN_BATTLE_TANK,
                                  FactionId::ELITE_PRECISION) < 0,
          "ground unit cannot spawn in the theater water channel");
    check(test_access(s).create_unit_with_type(fx(0.0f), fx(0.0f), UnitType::ELITE_PATROL_BOAT,
                                  FactionId::ELITE_PRECISION) >= 0,
          "patrol boat can spawn in the theater water channel");
    check(test_access(s).create_unit_with_type(fx(-12500.0f), fx(0.0f), UnitType::ELITE_MAIN_BATTLE_TANK,
                                  FactionId::ELITE_PRECISION) >= 0,
          "ground unit can spawn on a configured landmass");
}

TEST(structure_placement_validates_land_footprint_and_boundaries) {
    Simulation s;
    test_access(s).terrain().load_from_file("godot/project/scenarios/terrain.json");
    test_access(s).configure_world_size(fx(40000.0f), fx(40000.0f));
    test_access(s).configure_theater_landmasses(fx(-12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f),
                                   fx(12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f));
    s.start();
    check(s.validate_structure_placement(0, fx(-16500.0f), fx(-1500.0f)),
          "forward outpost accepts a clear land footprint");
    check(!s.validate_structure_placement(0, fx(0.0f), fx(0.0f)),
          "structure footprint rejects the theater water channel");
    check(!s.validate_structure_placement(0, fx(-19950.0f), fx(0.0f)),
          "structure footprint rejects a map-edge placement");
    check(s.validate_structure_placement(0, fx(-12500.0f), fx(0.0f)),
          "starting construction pad accepts an outpost footprint");
    test_access(s).pathfinding().block_world_area(Fixed::from_int(-16500), Fixed::from_int(-1500), Fixed::zero());
    check(!s.validate_structure_placement(0, fx(-16500.0f), fx(-1500.0f)),
          "structure footprint rejects an occupied strategic cell");
}

TEST(engineers_spawn_only_on_ground_suitable_for_construction) {
    Simulation s;
    test_access(s).terrain().load_from_file("godot/project/scenarios/terrain.json");
    test_access(s).configure_world_size(fx(40000.0f), fx(40000.0f));
    test_access(s).configure_theater_landmasses(fx(-12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f),
                                   fx(12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f));
    s.start();
    check(s.validate_engineer_placement(fx(-16500.0f), fx(-1500.0f)),
          "engineer accepts a clear, level construction site");
    check(test_access(s).create_unit_with_type(fx(-16500.0f), fx(-1500.0f),
                                  UnitType::INDUSTRIAL_ENGINEERING,
                                  FactionId::INDUSTRIAL_EXPERIMENTAL) >= 0,
          "engineer spawns on a valid construction site");
    check(!s.validate_engineer_placement(fx(0.0f), fx(0.0f)) &&
          test_access(s).create_unit_with_type(fx(0.0f), fx(0.0f), UnitType::INDUSTRIAL_ENGINEERING,
                                  FactionId::INDUSTRIAL_EXPERIMENTAL) < 0,
          "engineer rejects a water spawn unsuitable for construction");
    check(!s.validate_engineer_placement(fx(-19950.0f), fx(0.0f)) &&
          test_access(s).create_unit_with_type(fx(-19950.0f), fx(0.0f), UnitType::INDUSTRIAL_ENGINEERING,
                                  FactionId::INDUSTRIAL_EXPERIMENTAL) < 0,
          "engineer rejects a map-edge spawn without construction footprint");
    check(s.validate_engineer_placement(fx(-12500.0f), fx(0.0f)) &&
          test_access(s).create_unit_with_type(fx(-12500.0f), fx(0.0f), UnitType::INDUSTRIAL_ENGINEERING,
                                  FactionId::INDUSTRIAL_EXPERIMENTAL) >= 0,
          "engineer starts on the level construction pad");
    test_access(s).pathfinding().block_world_area(Fixed::from_int(-16500), Fixed::from_int(-1500), Fixed::zero());
    check(!s.validate_engineer_placement(fx(-16500.0f), fx(-1500.0f)) &&
          test_access(s).create_unit_with_type(fx(-16500.0f), fx(-1500.0f), UnitType::INDUSTRIAL_ENGINEERING,
                                  FactionId::INDUSTRIAL_EXPERIMENTAL) < 0,
          "engineer rejects an occupied construction site");
}

TEST(roads_validate_construct_and_apply_traversal_benefit) {
    Simulation s;
    test_access(s).configure_world_size(fx(40000.0f), fx(40000.0f));
    test_access(s).configure_theater_landmasses(fx(-12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f),
                                   fx(12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f));
    s.start();
    const auto base = test_access(s).create_faction_base(FactionId::INDUSTRIAL_EXPERIMENTAL, fx(-17500.0f), fx(-1500.0f));
    const auto engineer = static_cast<EntityId>(test_access(s).create_unit_with_type(
        fx(-17500.0f), fx(-1500.0f), UnitType::INDUSTRIAL_ENGINEERING,
        FactionId::INDUSTRIAL_EXPERIMENTAL));
    check(base != INVALID_ENTITY && engineer != INVALID_ENTITY, "road test creates a faction base and engineer");
    check(s.validate_road_placement(fx(-17500.0f), fx(-1500.0f), fx(-15000.0f), fx(-1500.0f)),
          "road accepts a clear land route");
    check(!s.validate_road_placement(fx(-500.0f), fx(0.0f), fx(500.0f), fx(0.0f)),
          "road rejects a route through the theater water channel");
    check(test_access(s).queue_road(engineer, FactionId::INDUSTRIAL_EXPERIMENTAL,
                       fx(-17500.0f), fx(-1500.0f), fx(-15000.0f), fx(-1500.0f)),
          "engineer queues a paid road construction");
    check(test_access(s).queue_road(engineer, FactionId::INDUSTRIAL_EXPERIMENTAL,
                       fx(-15000.0f), fx(-1500.0f), fx(-12500.0f), fx(-1500.0f)),
          "engineer queues a connected road segment");

    for (int tick = 0; tick < 700; ++tick) s.step();
    check(s.road_network().segments().size() == 2 &&
          s.road_network().segments()[0].completed && s.road_network().segments()[1].completed,
          "road construction completes and persists in the network");
    check(s.road_network().segments()[0].connected_segments.size() == 1 &&
          s.road_network().segments()[0].connected_segments.front() == s.road_network().segments()[1].id,
          "road segments record shared-endpoint connectivity");
    check(get_road_settings().material_cost == Amount::from_int(180) &&
          get_road_settings().traversal_cost < Fixed::one(),
          "road construction balance is loaded from content data");
    const int road_cell_x = test_access(s).pathfinding().to_grid_x(Fixed::from_int(-16000));
    const int road_cell_y = test_access(s).pathfinding().to_grid_y(Fixed::from_int(-1500));
    check(test_access(s).pathfinding().traversal_cost(road_cell_x, road_cell_y) < Fixed::one(),
          "completed road lowers traversal cost on covered navigation cells");
    check(test_access(s).pathfinding().movement_speed_multiplier(Fixed::from_int(-16000), Fixed::from_int(-1500)) > Fixed::one(),
          "completed road provides a measurable ground movement benefit");
}
TEST(off_road_travel_accumulates_wear_and_roads_reduce_it) {
    Simulation s;
    s.start();
    const auto road_tank = static_cast<EntityId>(test_access(s).create_unit_with_type(
        fx(0.0f), fx(0.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
    const auto off_road_tank = static_cast<EntityId>(test_access(s).create_unit_with_type(
        fx(0.0f), fx(10.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
    check(road_tank != INVALID_ENTITY && off_road_tank != INVALID_ENTITY,
          "wear test creates comparable ground vehicles");
    for (int x = 0; x <= 100; ++x) {
        test_access(s).pathfinding().set_traversal_cost(test_access(s).pathfinding().to_grid_x(fx_floor(static_cast<float>(x))),
                                           test_access(s).pathfinding().to_grid_y(Fixed::zero()),
                                           get_road_settings().traversal_cost);
    }
    check(s.issue_move_commands({road_tank}, FactionId::ELITE_PRECISION, fx(100.0f), fx(0.0f), fx(3)) == 1 &&
          s.issue_move_commands({off_road_tank}, FactionId::ELITE_PRECISION, fx(100.0f), fx(10.0f), fx(3)) == 1,
          "comparable vehicles accept road and off-road orders");
    for (int tick = 0; tick < 250; ++tick) s.step();
    float road_wear = 0.0f;
    float road_distance = 0.0f;
    float road_speed = 0.0f;
    float off_wear = 0.0f;
    float off_distance = 0.0f;
    float off_speed = 0.0f;
    check(float_wear(s, road_tank, road_wear, road_distance, road_speed) &&
          float_wear(s, off_road_tank, off_wear, off_distance, off_speed),
          "ground vehicles expose operational wear telemetry");
    check(off_distance > 10.0f && off_wear > road_wear * 2.0f && off_speed < road_speed,
          "long off-road movement accumulates more wear and a larger speed penalty than road travel");
    // Phase 1 removes the per-unit Energy wallet. Fuel consumption is a later
    // logistics phase, so this scenario asserts terrain wear only.
    check(off_road_unit_factor(UnitType::INDUSTRIAL_ENGINEERING) >
          off_road_unit_factor(UnitType::ELITE_MAIN_BATTLE_TANK),
          "unit-specific off-road resilience is content-authored");
}
TEST(civilian_area_blocks_ground_navigation) {
    Simulation s;
    test_access(s).configure_world_size(fx(40000.0f), fx(40000.0f));
    test_access(s).configure_theater_landmasses(fx(-12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f),
                                   fx(12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f));
    check(s.is_land_position(fx(-12500.0f), fx(6000.0f)), "civilian fixture begins on land");
    test_access(s).block_civilian_area(fx(-12500.0f), fx(6000.0f), fx(180.0f));
    check(!s.is_land_position(fx(-12500.0f), fx(6000.0f)), "civilian structures block their navigation footprint");
    check(s.is_land_position(fx(-12500.0f), fx(9000.0f)), "civilian blocking remains localized");
}

TEST(commands_hidden_attack_and_visibility_loss) {
    Simulation s; s.start();
    auto own = test_access(s).create_unit(fx(0), fx(0)).id, enemy = test_access(s).create_unit(fx(30), fx(0)).id;
    test_access(s).set_unit_faction(enemy, FactionId::MASS_WARFARE);
    test_access(s).component_manager().add_component(own, UnitData{Fixed::from_int(12), Fixed::from_int(10)});
    test_access(s).component_manager().remove_component<Weapon>(enemy);
    check(s.issue_attack_commands({own}, FactionId::ELITE_PRECISION, enemy) == 0, "hidden attack rejected");
    test_access(s).component_manager().get_component<UnitData>(own)->view_range = Fixed::from_int(40);
    check(s.issue_attack_commands({own}, FactionId::ELITE_PRECISION, enemy) == 1, "visible attack accepted");
    test_access(s).component_manager().get_component<UnitData>(own)->view_range = Fixed::from_int(10);
    s.step();
    check(test_access(s).component_manager().entities_with<AttackOrder>().empty(), "sensor loss invalidates pending attack");
    check(test_access(s).combat_manager().projectile_manager().projectiles().empty(), "automatic fire must not reveal hidden targets");
}
TEST(commands_explicit_attack_prefers_ordered_enemy) {
    Simulation s; s.start();
    auto own = test_access(s).create_unit(fx(0), fx(0)).id, near = test_access(s).create_unit(fx(10), fx(0)).id, ordered = test_access(s).create_unit(fx(0), fx(20)).id;
    test_access(s).set_unit_faction(near, FactionId::MASS_WARFARE);
    test_access(s).set_unit_faction(ordered, FactionId::MASS_WARFARE);
    test_access(s).component_manager().remove_component<Weapon>(near);
    test_access(s).component_manager().remove_component<Weapon>(ordered);
    check(s.issue_attack_commands({own}, FactionId::ELITE_PRECISION, ordered) == 1, "explicit enemy accepted");
    s.step();
    const auto& projectiles = test_access(s).combat_manager().projectile_manager().projectiles();
    check(!projectiles.empty(), "ordered attack fires projectile");
    check(mow::sim::abs(projectiles.front().vel_x) < Fixed::from_ratio(1, 1000) && projectiles.front().vel_y > Fixed::zero(), "projectile follows explicit target instead of nearer enemy");
}
TEST(commands_stop_simulation_freezes_ticks) {
    Simulation s; s.start(); auto own = test_access(s).create_unit(fx(0),fx(0)).id;
    s.issue_move_commands({own}, FactionId::ELITE_PRECISION, fx(20), fx(0), fx(3));
    s.stop(); frame_ms(s, 250);
    check(s.simulation_tick() == 0 && fl(s.get_unit_x(own)) == 0, "stopped simulation cannot consume commands or advance ticks");
}
TEST(commands_owned_factory_build_and_destruction) {
    Simulation s; s.start();
    test_access(s).ai_manager().set_faction_id(FactionId::INDUSTRIAL_EXPERIMENTAL);
    auto base = test_access(s).create_faction_base(FactionId::ELITE_PRECISION, fx(-100), fx(0));
    auto other = test_access(s).create_faction_base(FactionId::MASS_WARFARE, fx(100), fx(0));
    check(base != INVALID_ENTITY && other != INVALID_ENTITY && base != other, "real distinct factories created");
    auto p = test_access(s).production_manager();
    const auto initial = p.storages().at(base);
    s.step();
    check(p.storages().at(base).metal_storage == initial.metal_storage &&
          p.storages().at(base).energy_storage == initial.energy_storage, "commander has no automatic local resource income");
    p.add_resource_node(900, ResourceNode{fx(-80), fx(0), Amount::from_int(100000), Amount::from_int(100000), ResourceNode::Type::METAL, false});
    check(s.issue_harvest_commands({base}, FactionId::ELITE_PRECISION, fx(-80), fx(0)) == 1, "commander accepts a territory extraction claim");
    s.step();
    check(p.storages().at(base).metal_storage > initial.metal_storage, "claimed territory site credits shared materials to commander storage");
    check(s.issue_build_commands({other}, FactionId::ELITE_PRECISION, fx(0), fx(0), 0) == 0, "foreign factory rejects build");
    check(s.issue_build_commands({base}, FactionId::ELITE_PRECISION, fx(0), fx(0), 3) == 0, "foreign prototype rejects build");
    check(s.issue_build_commands({base}, FactionId::ELITE_PRECISION, fx(-90), fx(12), 0) == 1, "owned factory accepts unit with a player-selected rally target");
    s.step();
    check(p.production_lines().at(base).queue.size() == 1, "build command creates real queue");
    check(p.production_lines().at(base).queue.front().target_x == Fixed::from_int(-90) &&
          p.production_lines().at(base).queue.front().target_y == Fixed::from_int(12),
          "build command preserves the selected rally target in the queue");
    check(p.storages().at(base).metal_storage < initial.metal_storage, "build reserves material");
    for (int i = 0; i < 310; ++i) s.step();
    // The order builds a whole group (units/unit_groups.hpp) beside the two factories.
    check(p.get_construction_count() == 1 && s.entity_count() == 2 + units::group_size(static_cast<UnitType>(0)),
          "paid build produces its group through simulation");
    check(p.can_queue_unit(base, FactionId::ELITE_PRECISION, UnitType::ELITE_LONG_RANGE_ARTILLERY),
          "research is decided outside the match, so it does not gate artillery here");
    test_access(s).destroy_unit(base);
    check(s.issue_build_commands({base}, FactionId::ELITE_PRECISION, fx(0), fx(0), 0) == 0, "destroyed factory cannot build");
    const auto balance = p.storages().at(base).metal_storage;
    s.step();
    check(p.storages().at(base).metal_storage == balance, "destroyed economy stops gathering");
}
TEST(commands_retired_research_command_is_refused) {
    Simulation s; s.start();
    const auto base = test_access(s).create_faction_base(FactionId::ELITE_PRECISION, fx(-100), fx(0));
    check(s.issue_commands({base}, FactionId::ELITE_PRECISION, static_cast<CommandType>(RETIRED_RESEARCH_COMMAND), fx(0), fx(0), 0) == 0,
          "research cannot be started inside a match");
}
TEST(commands_runway_aircraft_ferries_in_airborne_from_outside_theater) {
    Simulation s;
    test_access(s).configure_world_size(fx(40000.0f), fx(40000.0f));
    test_access(s).configure_theater_landmasses(fx(-12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f),
                                  fx(12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f));
    s.start();
    const auto base = test_access(s).create_faction_base(FactionId::ELITE_PRECISION, fx(-15500.0f), fx(1000.0f));
    check(base != INVALID_ENTITY, "fighter ferry test creates its production line");
    check(s.issue_build_commands({base}, FactionId::ELITE_PRECISION, fx(0.0f), fx(0.0f),
                                 static_cast<uint8_t>(UnitType::ELITE_T1_FIGHTER)) == 0,
          "runway fighter remains unavailable before an airfield is active");
    test_access(s).territorial_control_manager().add_installation(
        fx(-15500.0f), fx(1000.0f), InstallationType::AIRFIELD, FactionId::ELITE_PRECISION);
    check(s.issue_build_commands({base}, FactionId::ELITE_PRECISION, fx(0.0f), fx(0.0f),
                                 static_cast<uint8_t>(UnitType::ELITE_T1_FIGHTER)) == 1,
          "active airfield accepts the paid fighter ferry request");
    for (int tick = 0; tick < 405; ++tick) s.step();
    const auto aircraft = test_access(s).component_manager().entities_with<Aircraft>(s.get_entity_list());
    check(aircraft.size() == 1, "completed fighter creates one real aircraft entity");
    const auto fighter = aircraft.front();
    const auto* state = test_access(s).component_manager().get_component<Aircraft>(fighter);
    check(state && state->status == Aircraft::Status::AIRBORNE,
          "off-map fighter begins tactical ingress airborne");
    const float entry_x = fl(s.get_unit_x(fighter));
    check(entry_x < -20000.0f, "fighter is initially observed beyond the west map edge");
    for (int tick = 0; tick < 20; ++tick) s.step();
    check(fl(s.get_unit_x(fighter)) >= -20000.0f && fl(s.get_unit_x(fighter)) > entry_x,
          "airborne fighter crosses the theater boundary under simulation movement");
}
TEST(commands_ferried_aircraft_lands_on_its_airfield_and_never_hovers) {
    Simulation s;
    test_access(s).configure_world_size(fx(40000.0f), fx(40000.0f));
    test_access(s).configure_theater_landmasses(fx(-12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f),
                                  fx(12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f));
    s.start();
    const float airfield_x = -15500.0f, airfield_y = 1000.0f;
    const auto base = test_access(s).create_faction_base(FactionId::ELITE_PRECISION, fx(airfield_x), fx(airfield_y));
    test_access(s).territorial_control_manager().add_installation(
        fx(airfield_x), fx(airfield_y), InstallationType::AIRFIELD, FactionId::ELITE_PRECISION);
    check(s.issue_build_commands({base}, FactionId::ELITE_PRECISION, fx(12000.0f), fx(0.0f),
                                 static_cast<uint8_t>(UnitType::ELITE_T1_FIGHTER)) == 1,
          "fighter ferry request with a far-away destination is accepted");
    EntityId fighter = INVALID_ENTITY;
    bool landed = false;
    float closest = 1e9f;
    for (int tick = 0; tick < 20 * 600 && !landed; ++tick) {
        s.step();
        if (fighter == INVALID_ENTITY) {
            const auto planes = test_access(s).component_manager().entities_with<Aircraft>(s.get_entity_list());
            if (!planes.empty()) fighter = planes.front();
        }
        if (fighter == INVALID_ENTITY) continue;
        const auto* state = test_access(s).component_manager().get_component<Aircraft>(fighter);
        if (!state) break;
        closest = std::min(closest, std::hypot(fl(s.get_unit_x(fighter)) - (airfield_x + fl(kAirfieldRunwayOffsetX)), fl(s.get_unit_y(fighter)) - airfield_y));
        landed = state->status == Aircraft::Status::ON_GROUND;
    }
    check(landed, "ferried fighter touches down instead of hovering");
    check(std::abs(fl(s.get_unit_x(fighter)) - (airfield_x + 43.0f)) < 1.0f &&
          std::abs(fl(s.get_unit_y(fighter)) - (airfield_y - 94.0f)) < 1.0f,
          "ferried fighter taxis to its own airfield apron");
    check(closest < 1.0f, "fighter rolls to rest on the main runway centre");
}
static EntityId landed_ferry_fighter(Simulation& s, float airfield_x, float airfield_y) {
    test_access(s).configure_world_size(fx(40000.0f), fx(40000.0f));
    test_access(s).configure_theater_landmasses(fx(-12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f),
                                  fx(12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f));
    s.start();
    const auto base = test_access(s).create_faction_base(FactionId::ELITE_PRECISION, fx(airfield_x), fx(airfield_y));
    test_access(s).territorial_control_manager().add_installation(
        fx(airfield_x), fx(airfield_y), InstallationType::AIRFIELD, FactionId::ELITE_PRECISION);
    s.issue_build_commands({base}, FactionId::ELITE_PRECISION, fx(0.0f), fx(0.0f),
                           static_cast<uint8_t>(UnitType::ELITE_T1_FIGHTER));
    for (int tick = 0; tick < 20 * 600; ++tick) {
        s.step();
        const auto planes = test_access(s).component_manager().entities_with<Aircraft>(s.get_entity_list());
        if (planes.empty()) continue;
        const auto* state = test_access(s).component_manager().get_component<Aircraft>(planes.front());
        if (state && state->status == Aircraft::Status::ON_GROUND) return planes.front();
    }
    return INVALID_ENTITY;
}

TEST(commands_ordered_aircraft_orbits_its_destination_and_never_stops) {
    Simulation s;
    const float ax = -15500.0f, ay = 1000.0f;
    const auto fighter = landed_ferry_fighter(s, ax, ay);
    check(fighter != INVALID_ENTITY, "orbit test has a landed fighter");
    const float target_x = ax + 3000.0f, target_y = ay;
    test_access(s).move_unit(fighter, fx(target_x), fx(target_y));
    float px = fl(s.get_unit_x(fighter)), py = fl(s.get_unit_y(fighter));
    bool ever_stopped = false;
    float farthest = 0.0f;
    for (int tick = 0; tick < 20 * 120; ++tick) {
        s.step();
        const float x = fl(s.get_unit_x(fighter)), y = fl(s.get_unit_y(fighter));
        if (tick > 20 && std::hypot(x - px, y - py) < 0.5f) ever_stopped = true;
        if (tick > 20 * 30) farthest = std::max(farthest, std::hypot(x - target_x, y - target_y));
        px = x; py = y;
    }
    const auto* state = test_access(s).component_manager().get_component<Aircraft>(fighter);
    check(state && state->status == Aircraft::Status::AIRBORNE, "ordered fighter stays in flight");
    check(!ever_stopped, "airborne fighter never stands still");
    check(farthest > 400.0f && farthest < 6000.0f, "fighter circles widely around the ordered spot");
}

TEST(commands_aircraft_returns_to_airfield_before_fuel_runs_out) {
    Simulation s;
    const float ax = -15500.0f, ay = 1000.0f;
    const auto fighter = landed_ferry_fighter(s, ax, ay);
    check(fighter != INVALID_ENTITY, "bingo test has a landed fighter");
    auto* state = test_access(s).component_manager().get_component<Aircraft>(fighter);
    check(state && state->fuel >= state->max_fuel, "landing refuels the aircraft");
    state->fuel = mow::sim::times(state->max_fuel, Fixed::from_ratio(1, 4));
    test_access(s).move_unit(fighter, fx(ax + 9000.0f), fx(ay));
    bool landed = false, crashed = false, took_off = false;
    float farthest = 0.0f;
    for (int tick = 0; tick < 20 * 900 && !landed; ++tick) {
        s.step();
        state = test_access(s).component_manager().get_component<Aircraft>(fighter);
        if (!state) { crashed = true; break; }
        if (state->status == Aircraft::Status::AIRBORNE) took_off = true;
        farthest = std::max(farthest, std::hypot(fl(s.get_unit_x(fighter)) - ax, fl(s.get_unit_y(fighter)) - ay));
        landed = took_off && state->status == Aircraft::Status::ON_GROUND;
    }
    check(!crashed, "aircraft is not lost to fuel exhaustion");
    check(landed, "low-fuel aircraft lands back on the friendly airfield");
    check(farthest > 500.0f, "aircraft actually flew out before turning back");
    check(state && state->fuel > mow::sim::times(state->max_fuel, Fixed::from_ratio(9, 10)), "airfield refuels the returned aircraft");
}
TEST(combat_projectile_pool_recycles_and_hits_between_ticks) {
    SpatialGrid grid(Fixed::from_int(10)); ComponentManager components;
    components.add_component(EntityId{1}, Position{fx(5),fx(0),fx(0)});
    components.add_component(EntityId{1}, Health{fx_amount(100),fx_amount(100)});
    components.add_component(EntityId{1}, Faction{FactionId::MASS_WARFARE});
    grid.insert(1,fx(5),fx(0));
    ShellRig projectiles(1);
    fire_shell(projectiles, 0,0,1,0,200,fx_amount(25),0,3,FactionId::ELITE_PRECISION);
    projectiles.update(grid,components);
    check(fl(components.get_component<Health>(1)->current)==75,"fast projectile hits target between tick endpoints");
    fire_shell(projectiles, 0,0,1,0,200,fx_amount(25),0,3,FactionId::ELITE_PRECISION);
    projectiles.update(grid,components);
    check(fl(components.get_component<Health>(1)->current)==50,"expired slot can fire again beyond lifetime shot cap");
}

TEST(commands_commanders_are_mobile_and_vision_is_positional) {
    Simulation s; s.start();
    auto base=test_access(s).create_faction_base(FactionId::ELITE_PRECISION,fx(-100),fx(0));
    check(s.issue_commands({base},FactionId::ELITE_PRECISION,CommandType::MOVE,fx(-90),fx(0))==1,"commander can receive movement");
    check(s.is_position_visible_to(FactionId::ELITE_PRECISION,fx(-95),fx(0)),"living commander reveals nearby position");
    check(!s.is_position_visible_to(FactionId::ELITE_PRECISION,fx(100),fx(0)),"distant projectile/contact position remains hidden");
    test_access(s).destroy_unit(base);
    check(!s.is_position_visible_to(FactionId::ELITE_PRECISION,fx(-95),fx(0)),"dead observer provides no position vision");
}
TEST(ai_prioritizes_observed_base_threat_over_nearer_enemy) {
    Simulation s; s.start();
    auto base=test_access(s).create_faction_base(FactionId::MASS_WARFARE,fx(100),fx(0));
    auto defender=test_access(s).create_unit_with_type(fx(50),fx(0),UnitType::MASS_SWARM_TANK,FactionId::MASS_WARFARE);
    auto threat=test_access(s).create_unit_with_type(fx(90),fx(0),UnitType::ELITE_MAIN_BATTLE_TANK,FactionId::ELITE_PRECISION);
    auto distraction=test_access(s).create_unit_with_type(fx(45),fx(0),UnitType::ELITE_MAIN_BATTLE_TANK,FactionId::ELITE_PRECISION);
    test_access(s).ai_manager().attack_enemy();
    bool responds=false;
    for (const auto& command:test_access(s).command_manager().get_local_commands())
        if(command.entity_id==defender) responds |= (command.cmd_type==static_cast<int>(CommandType::ATTACK) && command.extra==threat) ||
            (command.cmd_type==static_cast<int>(CommandType::MOVE) && command.target_x==9000);
    check(responds,"AI prioritizes visible command-center threat over nearer distraction");
}

TEST(harvest_command_creates_extractor_and_harvester_component) {
    Simulation s; s.start();
    rts::ResourceNode node{fx(50.0f), fx(50.0f), Amount::from_int(1000)};
    test_access(s).production_manager().add_resource_node(1, node);
    const auto base = test_access(s).create_faction_base(FactionId::ELITE_PRECISION, fx(-100), fx(0));
    check(base != INVALID_ENTITY, "faction has a storage facility before harvesting");
    
    auto unit = test_access(s).create_unit(fx(0), fx(0));
    auto unit_id = unit.id;
    test_access(s).set_unit_faction(unit_id, FactionId::ELITE_PRECISION);
    
    check(s.issue_harvest_commands({unit_id}, FactionId::ELITE_PRECISION, fx(50.0f), fx(50.0f)) == 1, "harvest command accepted");
    s.step();
    check(test_access(s).component_manager().get_component<Harvester>(unit_id) == nullptr, "the site is not taken while the unit is still 70 m away");
    for (int tick = 0; tick < 20 * 60 && !test_access(s).component_manager().get_component<Harvester>(unit_id); ++tick) s.step();
    
    auto* harvester = test_access(s).component_manager().get_component<Harvester>(unit_id);
    check(harvester != nullptr, "unit has Harvester component once it reaches the site");
    check(std::hypot(fl(s.get_unit_x(unit_id)) - 50.0f, fl(s.get_unit_y(unit_id)) - 50.0f) <= fl(balance_rules().economy.site_capture_radius), "and it is at the site");
    
    auto* position = test_access(s).component_manager().get_component<Position>(unit_id);
    check(position != nullptr, "unit has Position component");
    
    const auto& extractors = test_access(s).production_manager().extractors();
    check(!extractors.empty(), "extractor created for harvest position");
}

TEST(resource_sites_transfer_shared_materials_and_can_be_destroyed) {
    Simulation s; s.start();
    // The units now drive to the site, so keep the AI from spending meanwhile.
    test_access(s).enable_ai(false);
    const auto elite = test_access(s).create_faction_base(FactionId::ELITE_PRECISION, fx(-100), fx(0));
    const auto mass = test_access(s).create_faction_base(FactionId::MASS_WARFARE, fx(100), fx(0));
    test_access(s).production_manager().add_resource_node(900, ResourceNode{fx(0), fx(0), Amount::from_int(1000)});
    const Amount elite_before = test_access(s).production_manager().storages().at(elite).metal_storage;
    const Amount mass_before = test_access(s).production_manager().storages().at(mass).metal_storage;
    // A site changes hands when a unit reaches it, so each side sends one.
    const auto elite_unit = test_access(s).create_unit(fx(-60), fx(0)).id;
    test_access(s).set_unit_faction(elite_unit, FactionId::ELITE_PRECISION);
    const auto mass_unit = test_access(s).create_unit(fx(60), fx(0)).id;
    test_access(s).set_unit_faction(mass_unit, FactionId::MASS_WARFARE);
    const auto owner = [&s]() { return s.material_sites().at(0).owner; };

    check(s.issue_harvest_commands({elite_unit}, FactionId::ELITE_PRECISION, fx(0), fx(0)) == 1,
          "a unit is sent to claim the unowned material facility");
    s.step();
    check(owner() == -1 && s.material_sites().at(0).capturing, "the site is not claimed by the order alone");
    check(test_access(s).production_manager().storages().at(elite).metal_storage == elite_before, "and pays nothing yet");
    for (int tick = 0; tick < 20 * 30 && owner() != 0; ++tick) s.step();
    check(owner() == 0, "the site is claimed when the unit arrives");
    s.step();
    check(test_access(s).production_manager().storages().at(elite).metal_storage > elite_before,
          "claimed site increases the single Materials balance");
    check(test_access(s).production_manager().storages().at(mass).metal_storage == mass_before,
          "other resource categories are not tracked as separate site balances");

    check(s.issue_harvest_commands({mass_unit}, FactionId::MASS_WARFARE, fx(0), fx(0)) == 1,
          "an enemy unit may capture material facility");
    for (int tick = 0; tick < 20 * 30 && owner() != 1; ++tick) s.step();
    const Amount mass_captured = test_access(s).production_manager().storages().at(mass).metal_storage;
    s.step();
    check(owner() == 1 && test_access(s).production_manager().storages().at(mass).metal_storage > mass_captured,
          "captured site routes Materials to its new owner");
    check(test_access(s).destroy_resource_site(elite, fx(0), fx(0)), "commander can destroy a material facility");
    check(test_access(s).production_manager().resource_nodes().empty() && test_access(s).production_manager().extractors().empty(),
          "destroyed material facility no longer produces or remains capturable");
}

TEST(defend_command_moves_and_stops_unit) {
    Simulation s; s.start();
    auto unit = test_access(s).create_unit(fx(0), fx(0));
    auto unit_id = unit.id;
    test_access(s).set_unit_faction(unit_id, FactionId::ELITE_PRECISION);
    
    check(s.issue_defend_commands({unit_id}, FactionId::ELITE_PRECISION, fx(30.0f), fx(40.0f)) == 1, "defend command accepted");
    s.step();
    
    float x = fl(s.get_unit_x(unit_id));
    float y = fl(s.get_unit_y(unit_id));
    check(x > 0 && x < 31 && y > 0 && y < 41, "unit moves toward defend position and stops");
}
TEST(unit_route_query_reports_the_corners_the_unit_drives_through) {
    // A wall across the direct line forces the flow field around its top end.
    const auto build = [](Simulation& s) {
        s.start();
        // It is thicker than the 16-cell escape reach, so a vehicle that clips
        // a corner on its turning circle backs out instead of tunnelling.
        test_access(s).pathfinding().block_world_rectangle(Fixed::from_int(10), Fixed::from_int(-10), Fixed::from_int(10),
                                              Fixed::from_int(50));
        const auto tank = static_cast<EntityId>(test_access(s).create_unit_with_type(
            fx(-30.0f), fx(0.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
        check(tank != INVALID_ENTITY, "route test creates a ground vehicle");
        check(s.issue_move_commands({tank}, FactionId::ELITE_PRECISION, fx(40.0f), fx(0.0f), fx(3)) == 1,
              "route test vehicle accepts the move order");
        s.step();
        return tank;
    };
    Simulation s;
    const auto tank = build(s);
    std::vector<std::pair<float, float>> route;
    check(float_route(s, tank, route), "a moving unit reports a route");
    check(route.size() >= 3, "a route blocked by a wall has at least one turn");
    check(std::hypot(route.front().first - fl(s.get_unit_x(tank)), route.front().second - fl(s.get_unit_y(tank))) < 0.001f,
          "the route starts at the unit");
    check(std::hypot(route.back().first - 40.0f, route.back().second) < fl(movement::tuning().arrival_radius),
          "the route ends at the ordered destination");
    for (std::size_t index = 0; index + 1 < route.size(); ++index) {
        check(test_access(s).pathfinding().has_line_of_sight(fx_floor(route[index].first), fx_floor(route[index].second),
                                                fx_floor(route[index + 1].first), fx_floor(route[index + 1].second)),
              "no route leg crosses blocked ground");
    }
    bool bends = false;
    bool rounds_wall = false;
    for (std::size_t index = 1; index + 1 < route.size(); ++index) {
        const float in = std::atan2(route[index].second - route[index - 1].second, route[index].first - route[index - 1].first);
        const float out = std::atan2(route[index + 1].second - route[index].second, route[index + 1].first - route[index].first);
        if (std::abs(std::remainder(out - in, 2.0f * std::numbers::pi_v<float>)) > 0.35f) bends = true;
        rounds_wall = rounds_wall || route[index].second > 40.0f;
    }
    check(bends, "the route changes heading at its corners");
    check(rounds_wall, "the route turns around the open end of the wall");
    const auto drawn = route;
    const auto distance_to_drawn = [&drawn](float x, float y) {
        float best = std::numeric_limits<float>::infinity();
        for (std::size_t index = 0; index + 1 < drawn.size(); ++index) {
            const float ax = drawn[index].first, ay = drawn[index].second;
            const float bx = drawn[index + 1].first - ax, by = drawn[index + 1].second - ay;
            const float length_squared = bx * bx + by * by;
            const float t = length_squared > 0.0f
                ? std::clamp(((x - ax) * bx + (y - ay) * by) / length_squared, 0.0f, 1.0f) : 0.0f;
            best = std::min(best, std::hypot(x - (ax + t * bx), y - (ay + t * by)));
        }
        return best;
    };
    float deviation = 0.0f;

    const std::vector<std::pair<float, float>> corners(route.begin() + 1, route.end() - 1);
    std::vector<float> closest(corners.size(), std::numeric_limits<float>::infinity());
    bool rerouted_from_unit = false;
    for (int tick = 0; tick < 1200 && s.has_move_target(tank); ++tick) {
        s.step();
        const float x = fl(s.get_unit_x(tank));
        const float y = fl(s.get_unit_y(tank));
        for (std::size_t index = 0; index < corners.size(); ++index) {
            closest[index] = std::min(closest[index], std::hypot(x - corners[index].first, y - corners[index].second));
        }
        deviation = std::max(deviation, distance_to_drawn(x, y));
        if (tick == 40 && float_route(s, tank, route)) {
            rerouted_from_unit = std::hypot(route.front().first - x, route.front().second - y) < 0.001f &&
                std::hypot(route.back().first - 40.0f, route.back().second) < fl(movement::tuning().arrival_radius);
        }
    }
    check(!s.has_move_target(tank), "the vehicle completes the routed order");
    check(rerouted_from_unit, "the route follows the unit as it moves");
    for (std::size_t index = 0; index < corners.size(); ++index) {
        std::cout << "route corner " << index << " (" << corners[index].first << ", " << corners[index].second
                  << ") closest approach " << closest[index] << " m\n";
        check(closest[index] < 2.0f, "the vehicle passes within two navigation cells of every corner the route reported");
    }
    std::cout << "route largest deviation " << deviation << " m\n";
    // The drawn route is the cell path; the hull swings wide of each turn by
    // up to its turning radius.
    const auto* steering = test_access(s).component_manager().get_component<GroundSteering>(tank);
    const float turn_radius = steering ? fl(steering->minimum_turn_radius) : 0.0f;
    check(steering != nullptr && deviation < 2.0f * fl(test_access(s).pathfinding().cell_extent()) + turn_radius,
          "the vehicle stays within two navigation cells plus its turning radius of the route it was shown");
    check(!float_route(s, tank, route) && route.empty(), "an arrived unit reports no route");

    // Querying routes must not change the match: a twin match with no queries
    // ends in exactly the same place.
    Simulation queried;
    Simulation untouched;
    const auto queried_tank = build(queried);
    const auto untouched_tank = build(untouched);
    for (int tick = 0; tick < 200; ++tick) {
        float_route(queried, queried_tank, route);
        queried.step();
        untouched.step();
    }
    check(fl(queried.get_unit_x(queried_tank)) == fl(untouched.get_unit_x(untouched_tank)) &&
          fl(queried.get_unit_y(queried_tank)) == fl(untouched.get_unit_y(untouched_tank)),
          "route queries leave the simulation unchanged");
}

TEST(commands_fighter_approach_keeps_forward_speed_turns_gradually_and_rolls_on_main_runway) {
    for (const float sign : {-1.0f, 1.0f}) {
        Simulation s;
        test_access(s).configure_world_size(fx(40000.0f), fx(40000.0f));
        s.start();
        const float ax = -15500.0f, ay = sign * 1000.0f;
        const auto base = test_access(s).create_faction_base(FactionId::ELITE_PRECISION, fx(ax), fx(ay));
        test_access(s).territorial_control_manager().add_installation(fx(ax), fx(ay), InstallationType::AIRFIELD, FactionId::ELITE_PRECISION);
        check(s.issue_build_commands({base}, FactionId::ELITE_PRECISION, fx(ax), fx(ay),
              static_cast<uint8_t>(UnitType::ELITE_T1_FIGHTER)) == 1, "real fighter order accepted");
        EntityId fighter = INVALID_ENTITY;
        float previous_x = 0, previous_y = 0, previous_heading = 0, previous_altitude = 160, previous_bank = 0;
        bool saw_descent = false, saw_roll = false, landed = false;
        for (int tick = 0; tick < 20*300 && !landed; ++tick) {
            s.step();
            if (fighter == INVALID_ENTITY) {
                const auto planes = test_access(s).component_manager().entities_with<Aircraft>(s.get_entity_list());
                if (planes.empty()) continue;
                fighter = planes.front();
                previous_x = fl(s.get_unit_x(fighter));
                previous_y = fl(s.get_unit_y(fighter));
                previous_heading = fl(s.get_unit_heading(fighter));
                check((previous_y-ay)*sign >= 4400, "fighter enters far north or south of its airfield");
                continue;
            }
            float altitude = -1, pitch = 0, bank = 0;
            check(float_pose(s, fighter, altitude, pitch, bank), "native approach remains available through landing");
            const float x = fl(s.get_unit_x(fighter)), y = fl(s.get_unit_y(fighter));
            const float heading = fl(s.get_unit_heading(fighter));
            const float step = std::hypot(x-previous_x, y-previous_y);
            if (step > 6.1f) throw std::runtime_error("approach jump step="+std::to_string(step)+" tick="+std::to_string(tick)+" x="+std::to_string(x)+" y="+std::to_string(y)+" altitude="+std::to_string(altitude));
            if (!saw_roll) check(std::abs(std::remainder(heading-previous_heading, 2.0f*3.141592654f)) < 0.01f,
                                 "flight heading changes less than 0.57 degrees per native tick");
            check(altitude <= previous_altitude + 0.01f, "no vertical takeoff during landing");
            check(std::abs(bank-previous_bank) < 0.02f, "bank eases through the turn and levels before final");
            if (altitude > 0.1f) check(step >= 3.3f, "winged aircraft keeps forward airspeed while above ground");
            if (altitude < 150 && altitude > 1) {
                saw_descent = true;
                check(std::abs(x-(ax+fl(kAirfieldRunwayOffsetX))) < 0.01f, "descent is on the large runway centreline, never taxiway");
                check(std::abs(std::sin(heading)) < 0.001f, "aircraft aligns north/south before descent");
            }
            if (altitude == 0.0f && step > 0.1f && std::abs(x-(ax+fl(kAirfieldRunwayOffsetX))) < 0.01f) {
                saw_roll = true;
                check(std::abs(y-ay) <= 300, "ground rollout and taxi exit stay within the long runway");
            }
            const auto* state = test_access(s).component_manager().get_component<Aircraft>(fighter);
            landed = state && state->status == Aircraft::Status::ON_GROUND;
            previous_x=x; previous_y=y; previous_heading=heading; previous_altitude=altitude; previous_bank=bank;
        }
        check(landed && saw_descent && saw_roll, "real fighter completes flying descent and forward rollout");
        const float parked_heading = fl(s.get_unit_heading(fighter));
        for (int i=0;i<20;++i) s.step();
        check(std::abs(fl(s.get_unit_heading(fighter))-parked_heading) < 0.001f, "parked aircraft retains runway heading");
        check(std::hypot(fl(s.get_unit_x(fighter))-(ax+43.0f),fl(s.get_unit_y(fighter))-(ay-94.0f))<0.02f,
              "fighter rests in its apron parking slot");
        s.reset();
        float reset_altitude, reset_pitch, reset_bank;
        check(!float_pose(s, fighter, reset_altitude, reset_pitch, reset_bank), "reset clears retained landing poses");
    }
}

TEST(commands_multiple_fighters_taxi_to_distinct_apron_slots) {
    Simulation s;
    test_access(s).configure_world_size(fx(40000.0f), fx(40000.0f));
    s.start();
    test_access(s).enable_ai(false);
    const float ax = -15500.0f, ay = 1000.0f;
    const auto base = test_access(s).create_faction_base(FactionId::ELITE_PRECISION, fx(ax), fx(ay));
    test_access(s).territorial_control_manager().add_installation(fx(ax), fx(ay), InstallationType::AIRFIELD, FactionId::ELITE_PRECISION);
    for (int i = 0; i < 2; ++i)
        check(s.issue_build_commands({base}, FactionId::ELITE_PRECISION, fx(ax), fx(ay),
              static_cast<uint8_t>(UnitType::ELITE_T1_FIGHTER)) == 1, "both fighters are ordered");
    bool both_parked = false;
    for (int tick = 0; tick < 20 * 700 && !both_parked; ++tick) {
        s.step();
        const auto planes = test_access(s).component_manager().entities_with<Aircraft>(s.get_entity_list());
        if (planes.size() != 2) continue;
        both_parked = std::all_of(planes.begin(), planes.end(), [&](EntityId id) {
            const auto* state = test_access(s).component_manager().get_component<Aircraft>(id);
            return state && state->status == Aircraft::Status::ON_GROUND;
        });
    }
    check(both_parked, "both fighters finish landing and taxiing");
    const auto planes = test_access(s).component_manager().entities_with<Aircraft>(s.get_entity_list());
    if (planes.size() == 2) {
        const float gap = std::hypot(fl(s.get_unit_x(planes[0])) - fl(s.get_unit_x(planes[1])),
                                     fl(s.get_unit_y(planes[0])) - fl(s.get_unit_y(planes[1])));
        check(gap >= 27.0f, "parked fighters occupy separate apron positions");
        check(std::abs(fl(s.get_unit_x(planes[0])) - (ax + 43.0f)) < 1.0f &&
              std::abs(fl(s.get_unit_x(planes[1])) - (ax + 43.0f)) < 1.0f,
              "the first two slots are on the paved apron");
    }
}

TEST(one_order_moves_an_army_of_more_than_256_units_as_one_formation) {
    Simulation s; s.start();
    std::vector<EntityId> army;
    for (int i = 0; i < 1000; ++i)
        army.push_back(test_access(s).create_unit(fx(static_cast<float>(i % 40) * 8.0f), fx(static_cast<float>(i / 40) * 8.0f - 800.0f)).id);
    check(s.issue_move_commands(army, FactionId::ELITE_PRECISION, fx(150), fx(150), fx(4)) == army.size(),
          "the whole selection is ordered");
    s.step();
    std::set<std::pair<std::int64_t, std::int64_t>> places;
    for (const EntityId id : army) {
        const auto* target = test_access(s).component_manager().get_component<MoveTarget>(id);
        check(target != nullptr, "every unit has somewhere to go");
        places.emplace(target->arrival.x.raw(), target->arrival.y.raw());
    }
    check(places.size() == army.size(), "and a place of its own in the formation");
    check(s.issue_stop_commands(army, FactionId::ELITE_PRECISION) == army.size(), "and can all be stopped");
}
