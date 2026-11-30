// How a command carries a position (S24b-3 5C): two 16-bit numbers of steps, 100 to the metre in a
// theatre of 327 m or less and one to the metre in a larger one. These pin the numbers every order
// has always put on the wire, and the places they are read back as.

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "fx.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {

void check(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error(what);
}

struct Orderer {
    Simulation simulation;
    EntityId tank = INVALID_ENTITY;

    explicit Orderer(float world) {
        test_access(simulation).enable_ai(false);
        if (world > 0) test_access(simulation).configure_world_size(fx(world), fx(world));
        simulation.start();
        tank = static_cast<EntityId>(test_access(simulation).create_unit_with_type(fx(0.0f), fx(0.0f), UnitType::ELITE_MAIN_BATTLE_TANK,
                                                                      FactionId::ELITE_PRECISION));
        check(tank != INVALID_ENTITY, "a tank");
    }

    // The one command an order for this place queues, or false if the order is refused. (A defend
    // order is not asked whether the place is walkable, so any place on the wire can be given.)
    bool defend(float x, float y, InputCommand& out) {
        test_access(simulation).command_manager().clear_local_commands();
        if (simulation.issue_commands({tank}, FactionId::ELITE_PRECISION, CommandType::DEFEND, fx(x), fx(y)) != 1) return false;
        out = test_access(simulation).command_manager().get_local_commands().at(0);
        return true;
    }
};

struct Encoded {
    float metres;
    int steps;
};

void expect_steps(Orderer& orderer, const std::vector<Encoded>& rows) {
    std::string wrong;
    for (const Encoded& row : rows) {
        InputCommand command{};
        // Each value on each axis, so that neither is rounded another way.
        if (!orderer.defend(row.metres, 0.0f, command) || command.target_x != row.steps || command.target_y != 0) {
            wrong += "\nx " + std::to_string(row.metres) + " gave " + std::to_string(command.target_x);
        }
        if (!orderer.defend(0.0f, row.metres, command) || command.target_y != row.steps || command.target_x != 0) {
            wrong += "\ny " + std::to_string(row.metres) + " gave " + std::to_string(command.target_y);
        }
    }
    check(wrong.empty(), "encoded:" + wrong);
}

void expect_refused(Orderer& orderer, const std::vector<float>& values) {
    for (const float value : values) {
        InputCommand command{};
        check(!orderer.defend(value, 0.0f, command) && !orderer.defend(0.0f, value, command),
              "taken, though no command can carry it: " + std::to_string(value));
    }
}

}  // namespace

TEST(a_position_in_a_small_theatre_is_carried_in_hundredths_of_a_metre) {
    Orderer orderer(0.0f);   // the default theatre, 320 m
    expect_steps(orderer, {
        {0.0f, 0},
        {12.5f, 1250},
        {-105.25f, -10525},
        {0.125f, 13},       // 12.5 steps: halves go away from zero
        {-0.125f, -13},
        {0.285f, 29},
        {0.005f, 1},
        {-0.005f, -1},
        // The product of a position and 100 is rounded to single precision before it is rounded to a
        // step: these are just under half a step in exact figures and go up all the same.
        {200.014999389648437f, 20002},
        {200.044998168945312f, 20005},
        {-200.054992675781250f, -20006},
        {327.67f, 32767},
        {327.675f, 32767},
        {-327.68f, -32768},
    });
    expect_refused(orderer, {327.68f, -327.69f, 1000.0f, -40000.0f});
}

TEST(a_position_in_a_large_theatre_is_carried_in_whole_metres) {
    Orderer orderer(40000.0f);
    expect_steps(orderer, {
        {0.0f, 0},
        {0.5f, 1},
        {-0.5f, -1},
        {0.4999f, 0},
        {2.5f, 3},
        {1000.5f, 1001},
        {1000.49993896484375f, 1000},
        {12345.678f, 12346},
        {-19999.5f, -20000},
        {32767.25f, 32767},
        {-32768.25f, -32768},
    });
    expect_refused(orderer, {32767.5f, -32768.5f, 40000.0f, -1.0e9f});
}

TEST(a_formation_spacing_is_carried_at_the_same_scale_as_a_position) {
    struct Row { float world, spacing; std::uint32_t steps; };
    for (const Row& row : {Row{0.0f, 3.0f, 300u}, Row{0.0f, 3.005f, 301u}, Row{0.0f, 12.345f, 1235u}, Row{0.0f, 100.0f, 10000u},
                           Row{40000.0f, 3.0f, 3u}, Row{40000.0f, 3.5f, 4u}, Row{40000.0f, 99.4f, 99u}}) {
        Orderer orderer(row.world);
        for (const bool queued : {false, true}) {
            test_access(orderer.simulation).command_manager().clear_local_commands();
            check(orderer.simulation.issue_move_commands({orderer.tank}, FactionId::ELITE_PRECISION, fx(10.0f), fx(10.0f),
                                                         fx(row.spacing), queued) == 1,
                  "a move with spacing " + std::to_string(row.spacing));
            const InputCommand command = test_access(orderer.simulation).command_manager().get_local_commands().at(0);
            check(command.extra == (row.steps | (queued ? Simulation::MOVE_QUEUE_FLAG : 0u)),
                  std::to_string(row.spacing) + " gave " + std::to_string(command.extra));
        }
    }
    Orderer orderer(0.0f);
    for (const float bad : {2.999f, 0.0f, -3.0f, 100.001f, 1000.0f}) {
        check(orderer.simulation.issue_move_commands({orderer.tank}, FactionId::ELITE_PRECISION, fx(10.0f), fx(10.0f), fx(bad)) == 0,
              "a spacing out of range was taken: " + std::to_string(bad));
    }
}

TEST(a_road_order_carries_its_far_end_as_two_more_such_numbers) {
    Orderer orderer(40000.0f);
    Simulation& simulation = orderer.simulation;
    const auto engineer = static_cast<EntityId>(test_access(simulation).create_unit_with_type(
        fx(100.0f), fx(100.0f), UnitType::INDUSTRIAL_ENGINEERING, FactionId::ELITE_PRECISION));
    check(engineer != INVALID_ENTITY, "an engineer");
    check(test_access(simulation).create_faction_base(FactionId::ELITE_PRECISION, fx(0.0f), fx(500.0f)) != INVALID_ENTITY, "a base");
    test_access(simulation).set_reinforcement_resources(FactionId::ELITE_PRECISION, Amount::from_int(100000), Amount::from_int(100000));
    test_access(simulation).command_manager().clear_local_commands();
    check(simulation.issue_queue_road_command(engineer, FactionId::ELITE_PRECISION, fx(100.4f), fx(-200.5f), fx(-1234.5f), fx(777.25f)) == 1,
          "the road order: " + simulation.road_order_refusal(engineer, FactionId::ELITE_PRECISION, fx(100.4f), fx(-200.5f), fx(-1234.5f), fx(777.25f)));
    const InputCommand command = test_access(simulation).command_manager().get_local_commands().at(0);
    check(command.target_x == 100 && command.target_y == -201, "the near end");
    check(static_cast<std::int16_t>(command.extra >> 16) == -1235 && static_cast<std::int16_t>(command.extra & 0xFFFFu) == 777,
          "the far end");
}

// A command read back: the step count over the scale, to the nearest 1/65536, which is where the
// unit is then sent.
TEST(a_command_is_read_back_as_its_steps_over_the_scale) {
    struct Row { float world, x, y; int steps_x, steps_y, scale; };
    for (const Row& row : {Row{0.0f, 0.285f, -12.5f, 29, -1250, 100}, Row{0.0f, 150.014f, 3.07f, 15001, 307, 100},
                           // 100.07 m is 6558187.52 of the 65536ths: up to 6558188, not down.
                           Row{0.0f, -100.07f, 50.07f, -10007, 5007, 100},
                           Row{40000.0f, 1234.4f, -987.6f, 1234, -988, 1}}) {
        Orderer orderer(row.world);
        check(orderer.simulation.issue_commands({orderer.tank}, FactionId::ELITE_PRECISION, CommandType::MOVE, fx(row.x), fx(row.y)) == 1,
              "the move");
        const InputCommand command = test_access(orderer.simulation).command_manager().get_local_commands().at(0);
        check(command.target_x == row.steps_x && command.target_y == row.steps_y, "its steps");
        orderer.simulation.step();
        const Fixed x = Fixed::from_ratio(row.steps_x, row.scale);
        const Fixed y = Fixed::from_ratio(row.steps_y, row.scale);
        // The order as movement holds it, to the last raw count, and as it is shown.
        const auto targets = test_access(orderer.simulation).component_manager().entities_with<MoveTarget>();
        const auto* sent = test_access(orderer.simulation).component_manager().get_component<MoveTarget>(orderer.tank);
        check(targets.size() == 1 && sent && sent->arrival.x == x && sent->arrival.y == y,
              "where the unit is sent");
        const auto waypoints = orderer.simulation.get_unit_waypoints(orderer.tank);
        check(waypoints.size() == 1 && waypoints[0].first == x && waypoints[0].second == y, "as shown");
    }
}
