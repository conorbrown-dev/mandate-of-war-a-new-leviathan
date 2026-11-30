#include <cmath>
#include "edge/numbers.hpp"
#include "test_framework.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/simulation.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using rts::edge::ticks_covering;

using namespace rts;

namespace {
constexpr uint32_t kStation = 1;
constexpr uint32_t kJunction = 2;
constexpr uint32_t kPlayerLoad = 3;
constexpr uint32_t kEnemyLoad = 4;
constexpr uint32_t kEnemyStation = 5;
constexpr uint32_t kTrunk = 10;      // steel, civilian: station to junction
constexpr uint32_t kPlayerFeed = 11; // wood, player's: junction to the player's post
constexpr uint32_t kEnemyFeed = 12;  // wood, enemy's: junction to the enemy's post
constexpr Amount kStationOutput = Amount::from_int(120);
constexpr Amount kPostDemand = Amount::from_int(40);
constexpr float kStartMaterials = 1000.0f;
constexpr float kWorkRadius = 40.0f;   // balance_rules().power.work_radius, for positions read as float

// The tests place things in quarter metres, which Fixed holds exactly.
Fixed at(float metres) { return fx(metres); }
constexpr Amount mw(int whole) { return Amount::from_int(whole); }

void verify(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

// A civilian station at x=0 feeds a junction at x=1000; wooden lines run from
// there to the player's post (west, y=-500) and the enemy's (east, y=+500).
struct PowerTheater {
    Simulation simulation;
    EntityId player_base = INVALID_ENTITY;
    EntityId enemy_base = INVALID_ENTITY;
    EntityId engineer = INVALID_ENTITY;
    EntityId tank = INVALID_ENTITY;
    EntityId raider = INVALID_ENTITY;

    PowerTheater() {
        test_access(simulation).configure_world_size(fx(40000.0f), fx(40000.0f));
        simulation.start();
        test_access(simulation).enable_ai(false);
        player_base = test_access(simulation).create_faction_base(FactionId::ELITE_PRECISION, fx(-2000.0f), fx(-500.0f));
        enemy_base = test_access(simulation).create_faction_base(FactionId::MASS_WARFARE, fx(4000.0f), fx(500.0f));
        engineer = static_cast<EntityId>(test_access(simulation).create_unit_with_type(
            fx(900.0f), fx(-400.0f), UnitType::INDUSTRIAL_ENGINEERING, FactionId::ELITE_PRECISION));
        tank = static_cast<EntityId>(test_access(simulation).create_unit_with_type(
            fx(900.0f), fx(-300.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
        raider = static_cast<EntityId>(test_access(simulation).create_unit_with_type(
            fx(1100.0f), fx(-300.0f), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE));
        test_access(simulation).set_reinforcement_resources(FactionId::ELITE_PRECISION, fx_amount(kStartMaterials), fx_amount(0.0f));
        test_access(simulation).set_reinforcement_resources(FactionId::MASS_WARFARE, fx_amount(kStartMaterials), fx_amount(0.0f));

        PowerGrid& grid = test_access(simulation).power_grid();
        verify(grid.add_node({kStation, PowerNodeKind::STATION, at(0.0f), at(0.0f), -1, kStationOutput, mw(0)}), "station");
        verify(grid.add_node({kJunction, PowerNodeKind::JUNCTION, at(1000.0f), at(0.0f), -1, mw(0), mw(0)}), "junction");
        verify(grid.add_node({kPlayerLoad, PowerNodeKind::LOAD, at(-2000.0f), at(-500.0f), 0, mw(0), kPostDemand}), "player load");
        verify(grid.add_node({kEnemyLoad, PowerNodeKind::LOAD, at(4000.0f), at(500.0f), 1, mw(0), kPostDemand}), "enemy load");
        verify(grid.add_line(kTrunk, kStation, kJunction, PowerLineKind::STEEL, -1), "trunk");
        verify(grid.add_line(kPlayerFeed, kJunction, kPlayerLoad, PowerLineKind::WOOD, 0, {{at(1000.0f), at(-500.0f)}}), "player feed");
        verify(grid.add_line(kEnemyFeed, kJunction, kEnemyLoad, PowerLineKind::WOOD, 1, {{at(1000.0f), at(500.0f)}}), "enemy feed");
    }

    ~PowerTheater() { simulation.stop(); }

    const Power& power(EntityId base) { return test_access(simulation).production_manager().tactical_resources(base)->power; }
    float materials(EntityId base) { return fl(test_access(simulation).production_manager().tactical_resources(base)->materials.current); }
    const PowerLine& line(uint32_t id) { return *test_access(simulation).power_grid().line(id); }
    void run(int ticks) { for (int tick = 0; tick < ticks; ++tick) simulation.step(); }
    bool order(EntityId unit, FactionId side, Simulation::PowerOrder work, uint32_t target) {
        return simulation.issue_power_command(unit, side, work, target) == 1;
    }
    template <typename Done> bool run_until(Done done, int limit = 6000) {
        for (int tick = 0; tick < limit && !done(); ++tick) simulation.step();
        return done();
    }
    float gap_to_line(EntityId unit, uint32_t id) {
        return fl(*test_access(simulation).power_grid().distance_to_line(id, at(fl(simulation.get_unit_x(unit))), at(fl(simulation.get_unit_y(unit)))));
    }
};
}

TEST(power_reaches_each_side_through_an_unbroken_line_from_a_station) {
    PowerTheater theater;
    theater.run(2);
    verify(theater.power(theater.player_base).generation_mw == kStationOutput, "the player draws the station's output");
    verify(theater.power(theater.player_base).demand_mw == kPostDemand, "the player's post is the demand");
    verify(theater.power(theater.enemy_base).generation_mw == kStationOutput, "a civilian station feeds both sides");
    verify(!theater.power(theater.player_base).in_deficit(), "a supplied side has a reserve");
    verify(test_access(theater.simulation).power_grid().load_powered(kPlayerLoad), "the player's post is powered");
}

TEST(a_side_with_no_grid_keeps_the_power_state_it_was_given) {
    Simulation simulation;
    test_access(simulation).configure_world_size(fx(40000.0f), fx(40000.0f));
    simulation.start();
    test_access(simulation).enable_ai(false);
    const EntityId base = test_access(simulation).create_faction_base(FactionId::ELITE_PRECISION, fx(0.0f), fx(0.0f));
    test_access(simulation).production_manager().set_tactical_power(base, mw(12), mw(3));
    for (int tick = 0; tick < 5; ++tick) simulation.step();
    verify(test_access(simulation).production_manager().tactical_resources(base)->power.generation_mw == mw(12),
        "a match without a grid does not touch Power");
    simulation.stop();
}

TEST(power_line_is_cut_on_arrival_and_the_side_loses_its_power) {
    PowerTheater theater;
    verify(theater.order(theater.raider, FactionId::MASS_WARFARE, Simulation::PowerOrder::SEVER_LINE, kPlayerFeed),
        "the enemy is sent to cut the player's line");
    theater.run(2);
    verify(theater.line(kPlayerFeed).intact, "the line is not cut from a distance");
    verify(theater.gap_to_line(theater.raider, kPlayerFeed) > kWorkRadius, "the raider starts away from the line");
    verify(theater.run_until([&] { return !theater.line(kPlayerFeed).intact; }), "the raider cuts the line when it arrives");
    verify(theater.gap_to_line(theater.raider, kPlayerFeed) <= kWorkRadius, "the cut happens at the line");
    theater.run(2);
    verify(theater.power(theater.player_base).generation_mw == mw(0), "the player loses power income");
    verify(theater.power(theater.player_base).in_deficit(), "the player's post is now in deficit");
    verify(!test_access(theater.simulation).power_grid().load_powered(kPlayerLoad), "the player's post is dark");
    verify(theater.power(theater.enemy_base).generation_mw == kStationOutput, "the enemy keeps its own supply");
    const PowerLine& cut = theater.line(kPlayerFeed);
    verify(*test_access(theater.simulation).power_grid().distance_to_line(kPlayerFeed, cut.cut_x, cut.cut_y) < Fixed::from_ratio(1, 100),
        "the break is reported at a point on the line");
}

TEST(only_an_engineer_repairs_a_power_line_and_it_costs_materials) {
    PowerTheater theater;
    PowerGrid& grid = test_access(theater.simulation).power_grid();
    verify(!theater.order(theater.engineer, FactionId::ELITE_PRECISION, Simulation::PowerOrder::REPAIR_LINE, kPlayerFeed),
        "an intact line needs no repair");
    verify(grid.sever_line(kPlayerFeed, at(0.0f), at(-500.0f)), "the line is cut a kilometre from the engineer");
    verify(!theater.order(theater.tank, FactionId::ELITE_PRECISION, Simulation::PowerOrder::REPAIR_LINE, kPlayerFeed),
        "a tank cannot repair a line");
    verify(theater.simulation.power_order_refusal(theater.tank, Simulation::PowerOrder::REPAIR_LINE, kPlayerFeed) ==
        "ENGINEER REQUIRED TO REPAIR POWER LINES", "the refusal says why");
    verify(theater.order(theater.engineer, FactionId::ELITE_PRECISION, Simulation::PowerOrder::REPAIR_LINE, kPlayerFeed),
        "the engineer is sent to repair it");
    theater.run(2);
    verify(theater.materials(theater.player_base) == kStartMaterials, "nothing is paid before the engineer arrives");
    verify(theater.run_until([&] { return theater.line(kPlayerFeed).repair_ticks_left > 0; }), "the repair starts on arrival");
    verify(std::hypot(fl(theater.simulation.get_unit_x(theater.engineer)) - fl(theater.line(kPlayerFeed).cut_x),
                      fl(theater.simulation.get_unit_y(theater.engineer)) - fl(theater.line(kPlayerFeed).cut_y)) <= kWorkRadius + 20.0f,
        "the engineer works at the break, not anywhere along the line");
    const float cost = fl(grid.repair_cost(kPlayerFeed));
    verify(cost > 0.0f && std::abs(theater.materials(theater.player_base) - (kStartMaterials - cost)) < 0.01f,
        "the repair is paid for once, in Materials");
    verify(!theater.line(kPlayerFeed).intact, "the line stays down while it is repaired");
    theater.run(2);
    verify(theater.power(theater.player_base).generation_mw == mw(0), "no power flows during the repair");
    theater.run(static_cast<int>(grid.repair_ticks(kPlayerFeed)) + 5);
    verify(theater.line(kPlayerFeed).intact, "the repair finishes after its build time");
    verify(theater.power(theater.player_base).generation_mw == kStationOutput, "power income returns");
    verify(std::abs(theater.materials(theater.player_base) - (kStartMaterials - cost)) < 0.01f, "it is not charged twice");
}

TEST(wooden_power_lines_cost_less_than_steel_ones) {
    PowerTheater theater;
    PowerGrid& grid = test_access(theater.simulation).power_grid();
    // The same 1,000 m route in each kind.
    verify(grid.add_node({20, PowerNodeKind::JUNCTION, at(0.0f), at(3000.0f)}), "a");
    verify(grid.add_node({21, PowerNodeKind::JUNCTION, at(1000.0f), at(3000.0f)}), "b");
    verify(grid.add_line(30, 20, 21, PowerLineKind::WOOD, -1), "wood");
    verify(grid.add_line(31, 21, 20, PowerLineKind::STEEL, -1), "steel");
    verify(grid.repair_cost(30) > Amount::zero() && grid.repair_cost(30) < grid.repair_cost(31), "wood is cheaper than steel");
    verify(grid.repair_seconds(30) < grid.repair_seconds(31), "wood is quicker than steel");
}

TEST(power_line_repair_is_refused_without_the_materials) {
    PowerTheater theater;
    verify(test_access(theater.simulation).power_grid().sever_line(kPlayerFeed, at(1000.0f), at(-250.0f)), "the line is cut");
    test_access(theater.simulation).set_reinforcement_resources(FactionId::ELITE_PRECISION, fx_amount(5.0f), fx_amount(0.0f));
    verify(!theater.order(theater.engineer, FactionId::ELITE_PRECISION, Simulation::PowerOrder::REPAIR_LINE, kPlayerFeed),
        "a side that cannot pay is refused");
    verify(theater.simulation.power_order_refusal(theater.engineer, Simulation::PowerOrder::REPAIR_LINE, kPlayerFeed) ==
        "INSUFFICIENT MATERIALS", "the refusal says why");
    theater.run(400);
    verify(!theater.line(kPlayerFeed).intact && theater.materials(theater.player_base) == 5.0f, "nothing is spent or repaired");
}

TEST(capturing_a_power_line_denies_it_to_the_side_that_held_it) {
    PowerTheater theater;
    verify(theater.order(theater.tank, FactionId::ELITE_PRECISION, Simulation::PowerOrder::CAPTURE_LINE, kEnemyFeed),
        "the player is sent to take the enemy's line");
    theater.run(2);
    verify(theater.line(kEnemyFeed).owner == 1, "the line does not change hands on the order");
    verify(theater.run_until([&] { return theater.line(kEnemyFeed).owner == 0; }), "it changes hands when the unit arrives");
    theater.run(2);
    verify(theater.line(kEnemyFeed).intact, "a captured line is not damaged");
    verify(theater.power(theater.enemy_base).generation_mw == mw(0), "the enemy loses the power that line carried");
    verify(theater.power(theater.player_base).generation_mw == kStationOutput, "the player's own supply is unchanged");
    verify(!theater.order(theater.tank, FactionId::ELITE_PRECISION, Simulation::PowerOrder::CAPTURE_LINE, kEnemyFeed),
        "a line already held cannot be captured again");
}

TEST(a_captured_power_station_stops_feeding_the_other_side) {
    PowerTheater theater;
    verify(theater.order(theater.raider, FactionId::MASS_WARFARE, Simulation::PowerOrder::CAPTURE_STATION, kStation),
        "the enemy is sent to take the station");
    theater.run(2);
    verify(test_access(theater.simulation).power_grid().node(kStation)->owner == -1, "the station is not taken on the order");
    verify(theater.run_until([&] { return test_access(theater.simulation).power_grid().node(kStation)->owner == 1; }),
        "the station changes hands when the unit arrives");
    theater.run(2);
    verify(theater.power(theater.player_base).generation_mw == mw(0), "the player's lines now lead to an enemy station");
    verify(theater.power(theater.enemy_base).generation_mw == kStationOutput, "the enemy keeps drawing from it");
}

TEST(power_lines_always_draw_from_a_power_station) {
    PowerTheater theater;
    PowerGrid& grid = test_access(theater.simulation).power_grid();
    // A second load joined only to a junction: lines, but no station behind them.
    verify(grid.add_node({40, PowerNodeKind::JUNCTION, at(-6000.0f), at(6000.0f)}), "dead junction");
    verify(grid.add_node({41, PowerNodeKind::LOAD, at(-7000.0f), at(6000.0f), 2, mw(0), mw(10)}), "third side's load");
    verify(grid.add_line(42, 40, 41, PowerLineKind::WOOD, 2), "dead line");
    verify(grid.supply(2).generation_mw == mw(0) && !grid.load_powered(41), "a line with no station carries nothing");
    verify(grid.add_node({kEnemyStation, PowerNodeKind::STATION, at(-6000.0f), at(7000.0f), 2, mw(80), mw(0)}), "station");
    verify(grid.add_line(43, kEnemyStation, 40, PowerLineKind::STEEL, 2), "station line");
    verify(grid.supply(2).generation_mw == mw(80) && grid.load_powered(41), "joining a station brings power");
    verify(grid.supply(0).generation_mw == kStationOutput, "another side's station adds nothing to the player");
}

TEST(a_redirected_or_dead_unit_abandons_power_line_work) {
    PowerTheater redirected;
    verify(redirected.order(redirected.raider, FactionId::MASS_WARFARE, Simulation::PowerOrder::SEVER_LINE, kPlayerFeed), "ordered");
    redirected.run(2);
    verify(redirected.simulation.power_tasks().size() == 1, "the work is pending");
    test_access(redirected.simulation).move_unit(redirected.raider, fx(2500.0f), fx(1500.0f));
    redirected.run(600);
    verify(redirected.line(kPlayerFeed).intact && redirected.simulation.power_tasks().empty(), "a redirected unit cuts nothing");

    PowerTheater killed;
    verify(killed.order(killed.raider, FactionId::MASS_WARFARE, Simulation::PowerOrder::SEVER_LINE, kPlayerFeed), "ordered");
    killed.run(2);
    test_access(killed.simulation).component_manager().get_component<Health>(killed.raider)->is_dead = true;
    killed.run(2);
    verify(killed.line(kPlayerFeed).intact && killed.simulation.power_tasks().empty(), "a dead unit cuts nothing");
}

TEST(finished_structures_add_to_a_sides_power_demand) {
    PowerTheater theater;
    theater.run(2);
    test_access(theater.simulation).power_grid().add_structure_demand(0, structure_power_demand(1));
    theater.run(2);
    verify(theater.power(theater.player_base).demand_mw == kPostDemand + structure_power_demand(1),
        "a radar mast draws from the grid");
    verify(structure_power_demand(2) > structure_power_demand(0), "an airfield draws more than an outpost");
}

TEST(a_power_lines_length_samples_and_distances_agree_with_plain_geometry) {
    // Bent lines of both kinds, anywhere on the map, checked against double-precision geometry.
    uint32_t draw = 22;
    const auto place = [&draw] {
        draw = draw * 1664525u + 1013904223u;
        return static_cast<float>(static_cast<int>((draw >> 8) % 160001u) - 80000) * 0.25f;
    };
    for (int round = 0; round < 200; ++round) {
        PowerGrid grid;
        const float ax = place(), ay = place(), bx = place(), by = place(), cx = place(), cy = place();
        const auto kind = round % 2 == 0 ? PowerLineKind::WOOD : PowerLineKind::STEEL;
        verify(grid.add_node({1, PowerNodeKind::JUNCTION, at(ax), at(ay), -1, mw(0), mw(0)}), "one end");
        verify(grid.add_node({2, PowerNodeKind::JUNCTION, at(cx), at(cy), -1, mw(0), mw(0)}), "other end");
        verify(grid.add_line(9, 1, 2, kind, -1, {{at(bx), at(by)}}), "bent line");
        const double first = std::hypot(static_cast<double>(bx) - ax, static_cast<double>(by) - ay);
        const double second = std::hypot(static_cast<double>(cx) - bx, static_cast<double>(cy) - by);
        const float length = fl(grid.line(9)->length);
        verify(std::abs(length - (first + second)) < 0.01, "the same length");

        const PowerLineRules rules = power_line_rules(kind);
        const double price = static_cast<double>(rules.material_base.raw()) / 1.0e6 +
            static_cast<double>(rules.material_per_meter.raw()) / 1.0e6 * (static_cast<double>(grid.line(9)->length.raw()) / 65536.0);
        verify(grid.repair_cost(9) == Amount::from_int(std::llround(price)),
               "repairs cost whole Materials, rounded to the nearest");

        const auto samples = grid.sample_line(9, at(20.0f));
        verify(samples.front()[0] == at(ax) && samples.front()[1] == at(ay), "samples start at one end");
        verify(samples.back()[0] == at(cx) && samples.back()[1] == at(cy), "and finish at the other");
        for (size_t i = 1; i < samples.size(); ++i) {
            verify(std::hypot(fl(samples[i][0] - samples[i - 1][0]), fl(samples[i][1] - samples[i - 1][1])) < 20.01f,
                   "no further apart than asked");
        }
        // A point 30 m to the side of the middle of the first stretch is at most 30 m from the line.
        const float side_x = static_cast<float>((ax + bx) * 0.5 - (by - ay) / first * 30.0);
        const float side_y = static_cast<float>((ay + by) * 0.5 + (bx - ax) / first * 30.0);
        Fixed near_x, near_y;
        const float distance = fl(*grid.distance_to_line(9, at(side_x), at(side_y), &near_x, &near_y));
        const float nx = fl(near_x), ny = fl(near_y);
        verify(distance < 30.01f, "never further than the stretch it is beside");
        verify(std::abs(distance - std::hypot(static_cast<double>(side_x) - nx, static_cast<double>(side_y) - ny)) < 0.005,
               "and the nearest point given is that far away");
    }
}

// How long a repair takes, in ticks, is what the old float arithmetic made it: a rounded 1/300 of
// the line's length, on a length that was a float sum of its stretches. For many lengths that is
// one tick more than the exact figure (360 m of steel: 325, not 324; 50 m of wire: 163, not 162).
TEST(power_line_repairs_finish_on_the_old_ticks) {
    struct Case { PowerLineKind kind; float length; uint32_t ticks; };
    const Case cases[] = {
        {PowerLineKind::STEEL, 360.0f, 325},   {PowerLineKind::STEEL, 1000.0f, 367},  {PowerLineKind::STEEL, 1500.0f, 400},
        {PowerLineKind::STEEL, 2445.0f, 464},  {PowerLineKind::STEEL, 2520.0f, 469},  {PowerLineKind::STEEL, 3500.0f, 534},
        {PowerLineKind::STEEL, 22500.0f, 1800}, {PowerLineKind::WOOD, 50.0f, 163},    {PowerLineKind::WOOD, 1500.0f, 220},
        {PowerLineKind::WOOD, 1850.0f, 235},   {PowerLineKind::WOOD, 3500.0f, 300},   {PowerLineKind::WOOD, 12345.25f, 654},
        {PowerLineKind::WOOD, 22500.0f, 1061},
    };
    const auto repair_ticks = [](PowerGrid& grid, uint32_t id) {
        verify(grid.sever_line(id, at(0.0f), at(0.0f)) && grid.begin_repair(id, 0), "cut and under repair");
        uint32_t ticks = 0;
        while (!grid.line(id)->intact && ticks < 100000) {
            grid.update();
            ++ticks;
        }
        return ticks;
    };
    for (const Case& c : cases) {
        PowerGrid grid;
        verify(grid.add_node({1, PowerNodeKind::JUNCTION, at(0.0f), at(0.0f), -1, mw(0), mw(0)}), "one end");
        verify(grid.add_node({2, PowerNodeKind::JUNCTION, at(c.length), at(0.0f), -1, mw(0), mw(0)}), "other end");
        verify(grid.add_line(9, 1, 2, c.kind, -1), "line");
        const uint32_t ticks = repair_ticks(grid, 9);
        if (ticks != c.ticks) throw std::runtime_error(std::to_string(c.length) + " m takes " + std::to_string(ticks));
    }
    // Bent lines anywhere on the map, against the old formula written out in float.
    uint32_t draw = 7;
    const auto place = [&draw] {
        draw = draw * 1664525u + 1013904223u;
        return static_cast<float>(static_cast<int>((draw >> 8) % 160001u) - 80000) * 0.25f;
    };
    for (int round = 0; round < 3000; ++round) {
        const auto kind = round % 2 == 0 ? PowerLineKind::WOOD : PowerLineKind::STEEL;
        // Every other pair of lines is short, where the tick boundaries are densest.
        const float scale = round % 4 < 2 ? 1.0f : 0.03125f;
        const float xs[4] = {place() * scale, place() * scale, place() * scale, place() * scale};
        const float ys[4] = {place() * scale, place() * scale, place() * scale, place() * scale};
        PowerGrid grid;
        verify(grid.add_node({1, PowerNodeKind::JUNCTION, at(xs[0]), at(ys[0]), -1, mw(0), mw(0)}), "one end");
        verify(grid.add_node({2, PowerNodeKind::JUNCTION, at(xs[3]), at(ys[3]), -1, mw(0), mw(0)}), "other end");
        verify(grid.add_line(9, 1, 2, kind, -1, {{at(xs[1]), at(ys[1])}, {at(xs[2]), at(ys[2])}}), "line");
        float length = 0.0f;
        for (int i = 1; i < 4; ++i) length += distance_between(xs[i - 1], ys[i - 1], xs[i], ys[i]);
        const float base = kind == PowerLineKind::STEEL ? 15.0f : 8.0f;
        const float per_metre = kind == PowerLineKind::STEEL ? 1.0f / 300.0f : 1.0f / 500.0f;
        const uint32_t expected = ticks_covering((base + per_metre * length) * 1000.0f);
        const uint32_t ticks = repair_ticks(grid, 9);
        if (ticks != expected) {
            throw std::runtime_error("round " + std::to_string(round) + ": " + std::to_string(ticks) + " for " + std::to_string(expected));
        }
    }
}

TEST(power_grid_orders_play_back_from_the_command_log) {
    std::vector<InputCommand> orders;
    std::vector<uint64_t> hashes;
    {
        PowerTheater live;
        verify(live.order(live.raider, FactionId::MASS_WARFARE, Simulation::PowerOrder::SEVER_LINE, kPlayerFeed), "cut ordered");
        verify(live.order(live.tank, FactionId::ELITE_PRECISION, Simulation::PowerOrder::CAPTURE_LINE, kEnemyFeed), "capture ordered");
        for (int tick = 0; tick < 1200; ++tick) {
            live.simulation.step();
            if (tick % 20 == 0) hashes.push_back(live.simulation.state_hash());
        }
        verify(!live.line(kPlayerFeed).intact && live.line(kEnemyFeed).owner == 0, "both orders took effect live");
        orders = live.simulation.command_log();
    }
    PowerTheater replay;
    test_access(replay.simulation).play_back_commands(orders);
    size_t sample = 0;
    for (int tick = 0; tick < 1200; ++tick) {
        replay.simulation.step();
        if (tick % 20 == 0) verify(replay.simulation.state_hash() == hashes[sample++], "playback matches the live run");
    }
    verify(!replay.line(kPlayerFeed).intact && replay.line(kEnemyFeed).owner == 0, "the grid ends in the same state");

    PowerTheater idle;
    idle.run(1200);
    verify(idle.simulation.state_hash() != hashes.back(), "a run with no orders differs, so the comparison can fail");
}
