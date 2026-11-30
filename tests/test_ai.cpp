#include "ticks.hpp"
#include "test_framework.hpp"
#include "content/definitions.hpp"
#include "simulation/simulation.hpp"
#include "ecs/components/faction.hpp"
#include <chrono>
#include <limits>
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

EntityId spawn(Simulation& sim, float x, FactionId faction, float vision = 20.0f) {
    const auto entity = test_access(sim).create_unit(fx(x), fx(0.0f));
    test_access(sim).set_unit_faction(entity.id, faction);
    test_access(sim).component_manager().add_component(entity.id, UnitData{Fixed::from_int(10), fx(vision)});
    return entity.id;
}
}

// A side whose data gives it two kinds of scout must buy the same one on every machine, whatever
// order the catalog hands them over in.
TEST(ai_scout_choice_does_not_depend_on_the_order_the_catalog_gives) {
    const auto car = UnitType::MASS_SWARM_TANK, bike = UnitType::MASS_ASSAULT_VEHICLE;   // any two ids
    const auto chosen = [](std::initializer_list<UnitType> offered) {
        std::optional<UnitType> held;
        for (const UnitType type : offered) held = AIManager::preferred_scout(held, type);
        return held.value();
    };
    require(chosen({car, bike}) == car, "the lower id is chosen when it comes first");
    require(chosen({bike, car}) == car, "the lower id is chosen when it comes last");
    require(chosen({bike}) == bike, "a side's only scout is the choice");
}

TEST(ai_visibility_is_faction_scoped_and_sensor_limited) {
    Simulation sim;
    sim.start();
    test_access(sim).ai_manager().set_faction_id(FactionId::MASS_WARFARE);
    const auto observer = spawn(sim, 0, FactionId::MASS_WARFARE);
    spawn(sim, 1, FactionId::MASS_WARFARE);
    const auto boundary = spawn(sim, 20, FactionId::ELITE_PRECISION);
    spawn(sim, 100, FactionId::ELITE_PRECISION);
    for_ms(1000, [&] { test_access(sim).ai_manager().update(); });
    require(test_access(sim).ai_manager().get_visible_units().size() == 2, "Only own units are controllable");
    require(test_access(sim).ai_manager().get_enemy_units() == std::vector<EntityId>{boundary}, "Hidden enemies must not enter AI perception; sensor boundary is inclusive");
    test_access(sim).destroy_unit(observer);
    for_ms(1000, [&] { test_access(sim).ai_manager().update(); });
    require(test_access(sim).ai_manager().get_enemy_units() == std::vector<EntityId>{boundary}, "Overlapping friendly sensor retains detection");
    test_access(sim).component_manager().get_component<Position>(boundary)->x = fx(100);
    test_access(sim).spatial_grid().update(boundary, fx(100), fx(0));
    for_ms(1000, [&] { test_access(sim).ai_manager().update(); });
    require(test_access(sim).ai_manager().get_enemy_units().empty(), "Enemy moving out of sensor range is no longer observed");
    test_access(sim).component_manager().get_component<Position>(boundary)->x = fx(20);
    test_access(sim).spatial_grid().update(boundary, fx(20), fx(0));
    test_access(sim).component_manager().get_component<UnitData>(test_access(sim).ai_manager().get_visible_units()[0])->view_range = Fixed::zero();
    for_ms(1000, [&] { test_access(sim).ai_manager().update(); });
    require(test_access(sim).ai_manager().get_enemy_units().empty(), "Loss of final sensor removes current enemy visibility");
}

TEST(ai_visibility_rejects_dead_and_invalid_sensors) {
    Simulation sim;
    sim.start();
    const auto observer = spawn(sim, 0, FactionId::MASS_WARFARE);
    const auto enemy = spawn(sim, 10, FactionId::ELITE_PRECISION);
    test_access(sim).ai_manager().set_faction_id(FactionId::MASS_WARFARE);
    test_access(sim).component_manager().get_component<UnitData>(observer)->view_range = fx(std::numeric_limits<float>::quiet_NaN());
    for_ms(1000, [&] { test_access(sim).ai_manager().update(); });
    require(test_access(sim).ai_manager().get_enemy_units().empty(), "Non-finite sensor range must fail closed");
    test_access(sim).component_manager().get_component<UnitData>(observer)->view_range = Fixed::from_int(20);
    test_access(sim).component_manager().get_component<Health>(enemy)->is_dead = true;
    for_ms(1000, [&] { test_access(sim).ai_manager().update(); });
    require(test_access(sim).ai_manager().get_enemy_units().empty(), "Dead enemy must not be perceived as active");
    test_access(sim).component_manager().get_component<Health>(enemy)->is_dead = false;
    test_access(sim).component_manager().get_component<Health>(observer)->current = fx_amount(0);
    for_ms(1000, [&] { test_access(sim).ai_manager().update(); });
    require(test_access(sim).ai_manager().get_visible_units().empty(), "Dead observer must not remain controllable");
    require(test_access(sim).ai_manager().get_enemy_units().empty(), "Dead observer must not reveal enemies");
}

TEST(ai_visibility_reset_faction_and_decision_interval) {
    Simulation sim;
    sim.start();
    spawn(sim, 0, FactionId::MASS_WARFARE);
    spawn(sim, 10, FactionId::ELITE_PRECISION);
    const auto think = [&sim] { test_access(sim).ai_manager().update(); };
    for (int tick = 0; tick < 19; ++tick) think();
    require(test_access(sim).ai_manager().get_visible_units().empty(), "No decision before the interval is up");
    think();
    require(test_access(sim).ai_manager().get_visible_units().size() == 1, "The twentieth tick decides");
    test_access(sim).ai_manager().set_faction_id(FactionId::ELITE_PRECISION);
    require(test_access(sim).ai_manager().get_visible_units().empty() && test_access(sim).ai_manager().get_enemy_units().empty(), "Faction change invalidates old observations immediately");
    for_ms(1000, [&] { test_access(sim).ai_manager().update(); });
    sim.reset();
    require(test_access(sim).ai_manager().get_visible_units().empty() && test_access(sim).ai_manager().get_enemy_units().empty(), "Rematch clears AI observations");
    spawn(sim, 0, FactionId::MASS_WARFARE);
    for_ms(950, [&sim] { test_access(sim).ai_manager().update(); });
    require(test_access(sim).ai_manager().get_visible_units().empty(), "Rematch resets decision timer");
}

TEST(ai_visibility_instances_and_order_are_deterministic) {
    Simulation first, second;
    first.start();
    second.start();
    spawn(first, 0, FactionId::MASS_WARFARE);
    spawn(second, 0, FactionId::MASS_WARFARE);
    const auto a = spawn(first, 10, FactionId::ELITE_PRECISION);
    const auto b = spawn(first, -10, FactionId::ELITE_PRECISION);
    spawn(second, 10, FactionId::ELITE_PRECISION);
    spawn(second, -10, FactionId::ELITE_PRECISION);
    // Reverse spatial insertion order without changing the state.
    test_access(first).spatial_grid().insert(b, fx(-10), fx(0));
    test_access(first).spatial_grid().insert(a, fx(10), fx(0));
    for_ms(1000, [&] { test_access(first).ai_manager().update(); });
    for_ms(1000, [&] { test_access(second).ai_manager().update(); });
    require(test_access(first).ai_manager().get_enemy_units() == std::vector<EntityId>({a, b}), "Perception must be sorted and deduplicated");
    require(test_access(first).ai_manager().get_enemy_units() == test_access(second).ai_manager().get_enemy_units(), "Equal worlds produce identical perceptions");
    test_access(first).ai_manager().reset();
    require(test_access(second).ai_manager().get_enemy_units().size() == 2, "AI reset must not affect another simulation");
}

TEST(the_runtime_simulations_ai_manager_is_driven_by_its_ticks) {
    Simulation& sim = *runtime_simulation();
    sim.start();
    AIManager& ai = test_access(sim).ai_manager();
    ai.reset();
    require(ai.set_faction_index(1), "A side number is accepted");
    const auto spawn_typed = [&](float x, int type, int faction) {
        return test_access(sim).create_unit_with_type(fx(x), fx(0.0f), static_cast<UnitType>(type), static_cast<FactionId>(faction));
    };
    // An Assault Vehicle (type 4) survives the adjacent tank's first shot during the
    // one-second tick check below; a 60 hp Swarm Tank does not.
    require(spawn_typed(0, 4, 1) >= 0, "AI typed unit spawns");
    require(spawn_typed(1, 0, 0) >= 0, "Nearby enemy spawns");
    require(spawn_typed(300, 0, 0) >= 0, "Hidden enemy spawns");
    for_ms(1000, [&] { ai.update(); });
    require(ai.get_visible_units().size() == 1, "The manager observes simulation-owned faction units");
    require(ai.get_enemy_units().size() == 1, "Typed units use prototype vision, not global enemy access");
    require(!ai.set_faction_index(257), "A number past the last side is refused");
    require(!ai.set_faction_index(-1), "A negative number is refused");
    require(ai.get_visible_units().size() == 1, "Invalid faction must not wrap into valid identity");
    ai.reset();
    require(ai.get_visible_units().empty() && ai.get_enemy_units().empty(), "Reset clears the same manager");
    for (int tick = 0; tick < 20; ++tick) sim.step();
    require(ai.get_visible_units().size() == 1, "Fixed simulation ticks drive the manager");
    sim.start();
    require(ai.get_visible_units().empty() && ai.get_enemy_units().empty(), "Simulation restart clears AI state");
}

TEST(ai_tactical_focus_fire_retreat_and_operational_plan_are_authoritative) {
    Simulation sim;
    sim.start();
    const auto base = test_access(sim).create_faction_base(FactionId::MASS_WARFARE, fx(0), fx(0));
    const auto healthy = test_access(sim).create_unit_with_type(fx(5), fx(0), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
    const auto damaged = test_access(sim).create_unit_with_type(fx(6), fx(0), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
    const auto enemy = test_access(sim).create_unit_with_type(fx(15), fx(0), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION);
    auto* health = test_access(sim).component_manager().get_component<Health>(damaged);
    health->current = mow::sim::times(health->max, Fixed::from_ratio(1, 4));

    test_access(sim).ai_manager().set_faction_id(FactionId::MASS_WARFARE);
    for_ms(1000, [&] { test_access(sim).ai_manager().update(); });
    require(test_access(sim).ai_manager().focus_target() == enemy, "AI must choose one visible focus-fire target");
    require(test_access(sim).ai_manager().army_groups().size() == 1 &&
            test_access(sim).ai_manager().army_groups().front() == std::vector<EntityId>({
                EntityId{static_cast<uint32_t>(healthy)}, EntityId{static_cast<uint32_t>(damaged)}}),
            "Operational planner groups mobile units in stable entity order");
    require(std::abs(fl(test_access(sim).ai_manager().front_x()) - fl(sim.get_unit_x(enemy))) < 0.001f &&
            std::abs(fl(test_access(sim).ai_manager().staging_x()) - (fl(sim.get_unit_x(base)) + fl(sim.get_unit_x(enemy))) * 0.5f) < 0.001f,
            "Operational plan derives deterministic front and staging positions from public observed state");

    bool healthy_attacks = false, damaged_retreats = false;
    for (const auto& command : test_access(sim).command_manager().get_local_commands()) {
        healthy_attacks |= command.entity_id == healthy &&
            command.cmd_type == static_cast<uint8_t>(CommandType::ATTACK) && command.extra == enemy;
        damaged_retreats |= command.entity_id == damaged &&
            command.cmd_type == static_cast<uint8_t>(CommandType::MOVE) && command.target_x == 0 && command.target_y == 0;
    }
    require(healthy_attacks, "AI focus fire must submit the same validated ATTACK command as a human player");
    require(damaged_retreats, "Low-health unit must submit a validated retreat MOVE command to its base");
}

TEST(ai_equal_worlds_generate_identical_commands_and_plans) {
    const auto setup = [](Simulation& sim) {
        sim.start();
        test_access(sim).create_faction_base(FactionId::MASS_WARFARE, fx(0), fx(0));
        test_access(sim).create_unit_with_type(fx(5), fx(0), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
        test_access(sim).create_unit_with_type(fx(7), fx(0), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
        test_access(sim).create_unit_with_type(fx(15), fx(0), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION);
        test_access(sim).ai_manager().set_faction_id(FactionId::MASS_WARFARE);
        for_ms(1000, [&] { test_access(sim).ai_manager().update(); });
    };
    Simulation first, second;
    setup(first); setup(second);
    const auto first_commands = test_access(first).command_manager().get_local_commands();
    const auto second_commands = test_access(second).command_manager().get_local_commands();
    require(first_commands.size() == second_commands.size(), "Equal worlds must queue the same number of AI commands");
    for (size_t index = 0; index < first_commands.size(); ++index) {
        const auto& a = first_commands[index]; const auto& b = second_commands[index];
        require(a.entity_id == b.entity_id && a.player_id == b.player_id && a.cmd_type == b.cmd_type &&
                a.target_x == b.target_x && a.target_y == b.target_y && a.extra == b.extra,
                "Equal worlds must generate byte-identical authoritative AI commands");
    }
    require(test_access(first).ai_manager().focus_target() == test_access(second).ai_manager().focus_target() &&
            test_access(first).ai_manager().army_groups() == test_access(second).ai_manager().army_groups() &&
            test_access(first).ai_manager().front_x() == test_access(second).ai_manager().front_x() &&
            test_access(first).ai_manager().front_y() == test_access(second).ai_manager().front_y() &&
            test_access(first).ai_manager().staging_x() == test_access(second).ai_manager().staging_x() &&
            test_access(first).ai_manager().staging_y() == test_access(second).ai_manager().staging_y(),
            "Equal worlds must generate identical tactical and operational plans");
}

TEST(ai_strategic_production_uses_authoritative_commands) {
    Simulation sim;
    sim.start();
    const auto base = test_access(sim).create_faction_base(FactionId::MASS_WARFARE, fx(0), fx(0));
    test_access(sim).ai_manager().set_faction_id(FactionId::MASS_WARFARE);
    for_ms(1000, [&] { test_access(sim).ai_manager().update(); });
    bool production = false;
    for (const auto& command : test_access(sim).command_manager().get_local_commands()) {
        production |= command.entity_id == base && command.cmd_type == static_cast<uint8_t>(CommandType::BUILD);
    }
    require(production, "Strategic AI must issue deterministic production through authoritative commands");
    sim.step();
    require(!test_access(sim).production_manager().production_lines().at(base).queue.empty(),
            "Strategic build command must enter the authoritative production queue");
}

TEST(ai_strategic_expansion_claims_best_unclaimed_resource_with_authoritative_command) {
    Simulation sim;
    sim.start();
    test_access(sim).create_faction_base(FactionId::MASS_WARFARE, fx(0), fx(0));
    const auto scout = test_access(sim).create_unit_with_type(fx(5), fx(0), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
    test_access(sim).production_manager().add_resource_node(42, ResourceNode{fx(30), fx(0), Amount::from_int(100), Amount::from_int(100), ResourceNode::Type::METAL, false});
    test_access(sim).production_manager().add_resource_node(43, ResourceNode{fx(40), fx(0), Amount::from_int(200), Amount::from_int(200), ResourceNode::Type::METAL, false});
    test_access(sim).ai_manager().set_faction_id(FactionId::MASS_WARFARE);
    for_ms(1000, [&] { test_access(sim).ai_manager().update(); });
    require(test_access(sim).ai_manager().expansion_target() == 43, "Strategic expansion chooses the richest unclaimed resource with stable tie-breaking");
    bool harvest = false;
    for (const auto& command : test_access(sim).command_manager().get_local_commands()) {
        harvest |= command.entity_id == scout && command.cmd_type == static_cast<uint8_t>(CommandType::HARVEST) &&
            command.target_x == 4000 && command.target_y == 0;
    }
    require(harvest, "Strategic expansion must submit an authoritative HARVEST command");
    sim.step();
    require(!test_access(sim).production_manager().extractors().empty() &&
            test_access(sim).production_manager().extractors().begin()->second.resource_node_id == 43,
            "Strategic expansion command must create an extractor on the selected resource node");
}

TEST(ai_decision_latency_is_bounded_for_active_force) {
    Simulation sim;
    sim.start();
    test_access(sim).create_faction_base(FactionId::MASS_WARFARE, fx(0), fx(0));
    for (int index = 0; index < 128; ++index) {
        test_access(sim).create_unit_with_type(fx(static_cast<float>(index % 16) * 3.0f), fx(static_cast<float>(index / 16) * 3.0f),
                                  UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
        test_access(sim).create_unit_with_type(fx(40.0f + static_cast<float>(index % 16) * 3.0f), fx(static_cast<float>(index / 16) * 3.0f),
                                  UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION);
    }
    test_access(sim).ai_manager().set_faction_id(FactionId::MASS_WARFARE);
    const auto start = std::chrono::steady_clock::now();
    for_ms(1000, [&] { test_access(sim).ai_manager().update(); });
    const auto elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    require(elapsed_ms < 50.0, "128-unit AI decision must fit within the fixed 50 ms simulation tick budget");
    require(test_access(sim).ai_manager().army_groups().size() == 16, "Operational grouping must remain bounded and complete for active force");
}

namespace {
// The kind of order the AI gave a unit last, or none.
int last_order(Simulation& sim, EntityId unit) {
    int type = -1;
    for (const auto& command : test_access(sim).command_manager().get_local_commands()) {
        if (command.entity_id == unit) type = static_cast<int>(command.cmd_type);
    }
    return type;
}
}  // namespace

// A unit closes in on the focus target until it is within four fifths of the shorter of its weapon's
// range and its sight, the boundary included. The product is single precision's: 111 m gives
// 88.8000031 m.
TEST(ai_closes_in_until_four_fifths_of_the_shorter_of_range_and_sight) {
    struct Case { int range, sight; float within, beyond; };
    for (const Case& c : {Case{105, 400, 84.0f, 84.001f}, Case{400, 105, 84.0f, 84.001f}, Case{111, 400, 88.8f, 88.801f},
                          Case{400, 111, 88.8f, 88.801f}, Case{3, 400, 2.4f, 2.401f}}) {
        for (const bool near : {true, false}) {
            Simulation sim;
            sim.start();
            test_access(sim).enable_ai(false);
            test_access(sim).create_faction_base(FactionId::MASS_WARFARE, fx(0.0f), fx(-100.0f));
            const auto unit = static_cast<EntityId>(test_access(sim).create_unit_with_type(fx(0), fx(0), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE));
            const float distance = near ? c.within : c.beyond;
            const auto enemy = static_cast<EntityId>(
                test_access(sim).create_unit_with_type(fx(distance), fx(0), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
            test_access(sim).component_manager().get_component<Weapon>(unit)->range = Fixed::from_int(c.range);
            test_access(sim).component_manager().get_component<UnitData>(unit)->view_range = Fixed::from_int(c.sight);
            test_access(sim).ai_manager().set_faction_id(FactionId::MASS_WARFARE);
            test_access(sim).ai_manager().attack_enemy();
            require(test_access(sim).ai_manager().focus_target() == enemy, "the enemy is the focus");
            const auto wanted = near ? CommandType::ATTACK : CommandType::MOVE;
            require(last_order(sim, unit) == static_cast<int>(wanted),
                    ("at " + std::to_string(distance) + " m with range " + std::to_string(c.range) + " and sight " +
                     std::to_string(c.sight) + " the order is " + std::to_string(last_order(sim, unit))).c_str());
        }
    }
}

TEST(ai_focus_ties_go_to_the_lowest_id_and_threats_at_the_defence_radius_count) {
    // Two enemies exactly as far from the command post, on opposite sides: the lower id is the focus.
    for (const float first : {60.0f, -60.0f}) {
        Simulation sim;
        sim.start();
        test_access(sim).enable_ai(false);
        test_access(sim).create_faction_base(FactionId::MASS_WARFARE, fx(0.0f), fx(0.0f));
        const auto unit = static_cast<EntityId>(test_access(sim).create_unit_with_type(fx(0), fx(5), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE));
        test_access(sim).component_manager().get_component<UnitData>(unit)->view_range = Fixed::from_int(400);
        const auto a = static_cast<EntityId>(test_access(sim).create_unit_with_type(fx(first), fx(0), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
        const auto b = static_cast<EntityId>(test_access(sim).create_unit_with_type(fx(-first), fx(0), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
        test_access(sim).ai_manager().set_faction_id(FactionId::MASS_WARFARE);
        test_access(sim).ai_manager().attack_enemy();
        require(a < b && test_access(sim).ai_manager().focus_target() == a, "the lower id wins a tie");
    }
    // In an assault a unit that has not been sent out answers only a threat within the defence
    // radius of home, the radius included. (A radius of 100 m, to fit the small map; (60, 80) is
    // exactly that far.)
    std::string file = read_game_data("ai_doctrines.json");
    file.replace(file.find("\"defence_radius\": 1500"), 22, "\"defence_radius\": 100");
    const AIDoctrine close_guard = parse_ai_doctrines(file).doctrines.front();
    for (const bool inside : {true, false}) {
        Simulation sim;
        sim.start();
        test_access(sim).enable_ai(false);
        test_access(sim).create_faction_base(FactionId::MASS_WARFARE, fx(0.0f), fx(0.0f));
        const auto unit = static_cast<EntityId>(test_access(sim).create_unit_with_type(fx(0), fx(5), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE));
        test_access(sim).component_manager().get_component<UnitData>(unit)->view_range = Fixed::from_int(400);
        test_access(sim).create_unit_with_type(fx(inside ? 60.0f : 60.001f), fx(80.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION);
        test_access(sim).ai_manager().set_faction_id(FactionId::MASS_WARFARE);
        test_access(sim).ai_manager().set_doctrine(close_guard);
        test_access(sim).ai_manager().configure_assault(fx(-150.0f), fx(-150.0f), fx(150.0f), fx(150.0f), 100, 4, 200);
        test_access(sim).ai_manager().attack_enemy();
        require(test_access(sim).ai_manager().get_enemy_units().size() == 1, "the enemy is seen either way");
        require((last_order(sim, unit) >= 0) == inside, "only a threat within the radius calls the unit out");
    }
}
