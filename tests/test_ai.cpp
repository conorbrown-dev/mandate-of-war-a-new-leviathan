#include "ticks.hpp"
#include "test_framework.hpp"
#include "simulation/simulation.hpp"
#include "ecs/components/faction.hpp"
#include <chrono>
#include <limits>

using namespace rts;

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

EntityId spawn(Simulation& sim, float x, FactionId faction, float vision = 20.0f) {
    const auto entity = sim.create_unit(x, 0.0f);
    sim.set_unit_faction(entity.id, faction);
    sim.component_manager().add_component(entity.id, UnitData{Fixed::from_int(10), to_fixed(vision)});
    return entity.id;
}
}

TEST(ai_visibility_is_faction_scoped_and_sensor_limited) {
    Simulation sim;
    sim.start();
    sim.ai_manager().set_faction_id(FactionId::MASS_WARFARE);
    const auto observer = spawn(sim, 0, FactionId::MASS_WARFARE);
    spawn(sim, 1, FactionId::MASS_WARFARE);
    const auto boundary = spawn(sim, 20, FactionId::ELITE_PRECISION);
    spawn(sim, 100, FactionId::ELITE_PRECISION);
    for_ms(1000, [&] { sim.ai_manager().update(); });
    require(sim.ai_manager().get_visible_units().size() == 2, "Only own units are controllable");
    require(sim.ai_manager().get_enemy_units() == std::vector<EntityId>{boundary}, "Hidden enemies must not enter AI perception; sensor boundary is inclusive");
    sim.destroy_unit(observer);
    for_ms(1000, [&] { sim.ai_manager().update(); });
    require(sim.ai_manager().get_enemy_units() == std::vector<EntityId>{boundary}, "Overlapping friendly sensor retains detection");
    sim.component_manager().get_component<Position>(boundary)->x = 100;
    sim.spatial_grid().update(boundary, 100, 0);
    for_ms(1000, [&] { sim.ai_manager().update(); });
    require(sim.ai_manager().get_enemy_units().empty(), "Enemy moving out of sensor range is no longer observed");
    sim.component_manager().get_component<Position>(boundary)->x = 20;
    sim.spatial_grid().update(boundary, 20, 0);
    sim.component_manager().get_component<UnitData>(sim.ai_manager().get_visible_units()[0])->view_range = Fixed::zero();
    for_ms(1000, [&] { sim.ai_manager().update(); });
    require(sim.ai_manager().get_enemy_units().empty(), "Loss of final sensor removes current enemy visibility");
}

TEST(ai_visibility_rejects_dead_and_invalid_sensors) {
    Simulation sim;
    sim.start();
    const auto observer = spawn(sim, 0, FactionId::MASS_WARFARE);
    const auto enemy = spawn(sim, 10, FactionId::ELITE_PRECISION);
    sim.ai_manager().set_faction_id(FactionId::MASS_WARFARE);
    sim.component_manager().get_component<UnitData>(observer)->view_range = to_fixed(std::numeric_limits<float>::quiet_NaN());
    for_ms(1000, [&] { sim.ai_manager().update(); });
    require(sim.ai_manager().get_enemy_units().empty(), "Non-finite sensor range must fail closed");
    sim.component_manager().get_component<UnitData>(observer)->view_range = Fixed::from_int(20);
    sim.component_manager().get_component<Health>(enemy)->is_dead = true;
    for_ms(1000, [&] { sim.ai_manager().update(); });
    require(sim.ai_manager().get_enemy_units().empty(), "Dead enemy must not be perceived as active");
    sim.component_manager().get_component<Health>(enemy)->is_dead = false;
    sim.component_manager().get_component<Health>(observer)->current = to_amount(0);
    for_ms(1000, [&] { sim.ai_manager().update(); });
    require(sim.ai_manager().get_visible_units().empty(), "Dead observer must not remain controllable");
    require(sim.ai_manager().get_enemy_units().empty(), "Dead observer must not reveal enemies");
}

TEST(ai_visibility_reset_faction_and_decision_interval) {
    Simulation sim;
    sim.start();
    spawn(sim, 0, FactionId::MASS_WARFARE);
    spawn(sim, 10, FactionId::ELITE_PRECISION);
    const auto think = [&sim] { sim.ai_manager().update(); };
    for (int tick = 0; tick < 19; ++tick) think();
    require(sim.ai_manager().get_visible_units().empty(), "No decision before the interval is up");
    think();
    require(sim.ai_manager().get_visible_units().size() == 1, "The twentieth tick decides");
    sim.ai_manager().set_faction_id(FactionId::ELITE_PRECISION);
    require(sim.ai_manager().get_visible_units().empty() && sim.ai_manager().get_enemy_units().empty(), "Faction change invalidates old observations immediately");
    for_ms(1000, [&] { sim.ai_manager().update(); });
    sim.reset();
    require(sim.ai_manager().get_visible_units().empty() && sim.ai_manager().get_enemy_units().empty(), "Rematch clears AI observations");
    spawn(sim, 0, FactionId::MASS_WARFARE);
    for_ms(950, [&sim] { sim.ai_manager().update(); });
    require(sim.ai_manager().get_visible_units().empty(), "Rematch resets decision timer");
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
    first.spatial_grid().insert(b, -10, 0);
    first.spatial_grid().insert(a, 10, 0);
    for_ms(1000, [&] { first.ai_manager().update(); });
    for_ms(1000, [&] { second.ai_manager().update(); });
    require(first.ai_manager().get_enemy_units() == std::vector<EntityId>({a, b}), "Perception must be sorted and deduplicated");
    require(first.ai_manager().get_enemy_units() == second.ai_manager().get_enemy_units(), "Equal worlds produce identical perceptions");
    first.ai_manager().reset();
    require(second.ai_manager().get_enemy_units().size() == 2, "AI reset must not affect another simulation");
}

TEST(the_runtime_simulations_ai_manager_is_driven_by_its_ticks) {
    Simulation& sim = *runtime_simulation();
    sim.start();
    AIManager& ai = sim.ai_manager();
    ai.reset();
    require(ai.set_faction_index(1), "A side number is accepted");
    const auto spawn_typed = [&](float x, int type, int faction) {
        return sim.create_unit_with_type(x, 0.0f, static_cast<UnitType>(type), static_cast<FactionId>(faction));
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
    const auto base = sim.create_faction_base(FactionId::MASS_WARFARE, 0, 0);
    const auto healthy = sim.create_unit_with_type(5, 0, UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
    const auto damaged = sim.create_unit_with_type(6, 0, UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
    const auto enemy = sim.create_unit_with_type(15, 0, UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION);
    auto* health = sim.component_manager().get_component<Health>(damaged);
    health->current = mow::sim::times(health->max, Fixed::from_ratio(1, 4));

    sim.ai_manager().set_faction_id(FactionId::MASS_WARFARE);
    for_ms(1000, [&] { sim.ai_manager().update(); });
    require(sim.ai_manager().focus_target() == enemy, "AI must choose one visible focus-fire target");
    require(sim.ai_manager().army_groups().size() == 1 &&
            sim.ai_manager().army_groups().front() == std::vector<EntityId>({
                EntityId{static_cast<uint32_t>(healthy)}, EntityId{static_cast<uint32_t>(damaged)}}),
            "Operational planner groups mobile units in stable entity order");
    require(std::abs(to_coord(sim.ai_manager().front_x()) - sim.get_unit_x(enemy)) < 0.001f &&
            std::abs(to_coord(sim.ai_manager().staging_x()) - (sim.get_unit_x(base) + sim.get_unit_x(enemy)) * 0.5f) < 0.001f,
            "Operational plan derives deterministic front and staging positions from public observed state");

    bool healthy_attacks = false, damaged_retreats = false;
    for (const auto& command : sim.command_manager().get_local_commands()) {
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
        sim.create_faction_base(FactionId::MASS_WARFARE, 0, 0);
        sim.create_unit_with_type(5, 0, UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
        sim.create_unit_with_type(7, 0, UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
        sim.create_unit_with_type(15, 0, UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION);
        sim.ai_manager().set_faction_id(FactionId::MASS_WARFARE);
        for_ms(1000, [&] { sim.ai_manager().update(); });
    };
    Simulation first, second;
    setup(first); setup(second);
    const auto first_commands = first.command_manager().get_local_commands();
    const auto second_commands = second.command_manager().get_local_commands();
    require(first_commands.size() == second_commands.size(), "Equal worlds must queue the same number of AI commands");
    for (size_t index = 0; index < first_commands.size(); ++index) {
        const auto& a = first_commands[index]; const auto& b = second_commands[index];
        require(a.entity_id == b.entity_id && a.player_id == b.player_id && a.cmd_type == b.cmd_type &&
                a.target_x == b.target_x && a.target_y == b.target_y && a.extra == b.extra,
                "Equal worlds must generate byte-identical authoritative AI commands");
    }
    require(first.ai_manager().focus_target() == second.ai_manager().focus_target() &&
            first.ai_manager().army_groups() == second.ai_manager().army_groups() &&
            first.ai_manager().front_x() == second.ai_manager().front_x() &&
            first.ai_manager().front_y() == second.ai_manager().front_y() &&
            first.ai_manager().staging_x() == second.ai_manager().staging_x() &&
            first.ai_manager().staging_y() == second.ai_manager().staging_y(),
            "Equal worlds must generate identical tactical and operational plans");
}

TEST(ai_strategic_production_uses_authoritative_commands) {
    Simulation sim;
    sim.start();
    const auto base = sim.create_faction_base(FactionId::MASS_WARFARE, 0, 0);
    sim.ai_manager().set_faction_id(FactionId::MASS_WARFARE);
    for_ms(1000, [&] { sim.ai_manager().update(); });
    bool production = false;
    for (const auto& command : sim.command_manager().get_local_commands()) {
        production |= command.entity_id == base && command.cmd_type == static_cast<uint8_t>(CommandType::BUILD);
    }
    require(production, "Strategic AI must issue deterministic production through authoritative commands");
    sim.step();
    require(!sim.production_manager().production_lines().at(base).queue.empty(),
            "Strategic build command must enter the authoritative production queue");
}

TEST(ai_strategic_expansion_claims_best_unclaimed_resource_with_authoritative_command) {
    Simulation sim;
    sim.start();
    sim.create_faction_base(FactionId::MASS_WARFARE, 0, 0);
    const auto scout = sim.create_unit_with_type(5, 0, UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
    sim.production_manager().add_resource_node(42, ResourceNode{rts::to_fixed(30), rts::to_fixed(0), Amount::from_int(100), Amount::from_int(100), ResourceNode::Type::METAL, false});
    sim.production_manager().add_resource_node(43, ResourceNode{rts::to_fixed(40), rts::to_fixed(0), Amount::from_int(200), Amount::from_int(200), ResourceNode::Type::METAL, false});
    sim.ai_manager().set_faction_id(FactionId::MASS_WARFARE);
    for_ms(1000, [&] { sim.ai_manager().update(); });
    require(sim.ai_manager().expansion_target() == 43, "Strategic expansion chooses the richest unclaimed resource with stable tie-breaking");
    bool harvest = false;
    for (const auto& command : sim.command_manager().get_local_commands()) {
        harvest |= command.entity_id == scout && command.cmd_type == static_cast<uint8_t>(CommandType::HARVEST) &&
            command.target_x == 4000 && command.target_y == 0;
    }
    require(harvest, "Strategic expansion must submit an authoritative HARVEST command");
    sim.step();
    require(!sim.production_manager().extractors().empty() &&
            sim.production_manager().extractors().begin()->second.resource_node_id == 43,
            "Strategic expansion command must create an extractor on the selected resource node");
}

TEST(ai_decision_latency_is_bounded_for_active_force) {
    Simulation sim;
    sim.start();
    sim.create_faction_base(FactionId::MASS_WARFARE, 0, 0);
    for (int index = 0; index < 128; ++index) {
        sim.create_unit_with_type(static_cast<float>(index % 16) * 3.0f, static_cast<float>(index / 16) * 3.0f,
                                  UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
        sim.create_unit_with_type(40.0f + static_cast<float>(index % 16) * 3.0f, static_cast<float>(index / 16) * 3.0f,
                                  UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION);
    }
    sim.ai_manager().set_faction_id(FactionId::MASS_WARFARE);
    const auto start = std::chrono::steady_clock::now();
    for_ms(1000, [&] { sim.ai_manager().update(); });
    const auto elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    require(elapsed_ms < 50.0, "128-unit AI decision must fit within the fixed 50 ms simulation tick budget");
    require(sim.ai_manager().army_groups().size() == 16, "Operational grouping must remain bounded and complete for active force");
}
