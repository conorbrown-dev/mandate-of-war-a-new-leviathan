#pragma once
// THE TESTS' WRITABLE WAY INTO A MATCH. A test stages a world, and changes a running one, directly:
// `test_access(sim).create_unit(x, y)`, `test_access(sim).component_manager()`. A host cannot: these
// members of Simulation are private, and only the tests, the sim's tests and the benchmarks may name
// this seam (tools/check_host_access.py, CTest host_write_access). It adds nothing and decides
// nothing: each member is the simulation's own, under its own name.

#include <utility>

#include "simulation/simulation.hpp"
#include "combat_rig.hpp"
#include "logistics_rig.hpp"
#include "production_rig.hpp"
#include "requisition_rig.hpp"
#include "territory_rig.hpp"

namespace rts {

#define MOW_TEST_FORWARD(name) \
    template <class... Arguments> \
    decltype(auto) name(Arguments&&... arguments) const { \
        return simulation.name(std::forward<Arguments>(arguments)...); \
    }

struct SimulationTestAccess {
    Simulation& simulation;

    // The managers and resources, writable.
    Pathfinding& pathfinding() const { return simulation.world_.grids.ground; }
    Pathfinding& naval_pathfinding() const { return simulation.world_.grids.naval; }
    // Logistics' functions on the match's state, for a test that stages or runs a piece of it.
    LogisticsRig logistics_manager() const { return {simulation.world_.logistics, simulation.world_.components}; }
    // Combat's functions on the match's shells, for a test that runs a piece of combat by itself.
    CombatRig combat_manager() const { return {simulation.world_.projectiles, simulation.target_index_}; }
    SpatialGrid& spatial_grid() const { return simulation.world_.spatial; }
    // Production's and the economy's functions on the match's state.
    ProductionRig production_manager() const { return ProductionRig(simulation.world_.production); }
    RequisitionRig requisition_manager() const { return RequisitionRig(simulation.world_.requisitions); }
    CommandManager& command_manager() const { return simulation.world_.commands; }
    ComponentManager& component_manager() const { return simulation.world_.components; }
    AIManager& ai_manager() const { return *simulation.ai_manager_; }
    AiPlayer& ai_player() const { return *simulation.ai_player_; }
    Terrain& terrain() const { return simulation.world_.terrain; }
    SiteState& sites() const { return simulation.world_.sites; }
    TerritoryRig territorial_control() const { return TerritoryRig(simulation.world_.territory); }
    TerritoryRig territorial_control_manager() const { return TerritoryRig(simulation.world_.territory); }
    TerritoryState& territory() const { return simulation.world_.territory; }
    PortNetwork& port_network() const { return simulation.world_.ports; }
    PowerGrid& power_grid() const { return simulation.world_.power_grid; }
    MatchRecord& match_record() const { return simulation.world_.match_record; }
    Pathfinding& navigation_for(EntityId entity) const { return simulation.navigation_for(entity); }

    // The direct orders, spawns, set-up calls and writes.
    MOW_TEST_FORWARD(create_unit)
    MOW_TEST_FORWARD(move_unit)
    MOW_TEST_FORWARD(move_unit_with_route)
    MOW_TEST_FORWARD(queue_unit_move_with_route)
    void move_units_formation(const std::vector<EntityId>& entities, Fixed x, Fixed y, Fixed spacing,
                              bool queued = false) const {
        simulation.move_units_formation(entities, x, y, spacing, queued);
    }
    MOW_TEST_FORWARD(stop_unit)
    MOW_TEST_FORWARD(attack_unit)
    MOW_TEST_FORWARD(destroy_unit)
    MOW_TEST_FORWARD(patrol_unit)
    MOW_TEST_FORWARD(return_unit)
    MOW_TEST_FORWARD(build_structure)
    MOW_TEST_FORWARD(install_fob)
    MOW_TEST_FORWARD(requisition_unit)
    MOW_TEST_FORWARD(harvest_resource)
    MOW_TEST_FORWARD(destroy_resource_site)
    MOW_TEST_FORWARD(defend_area)
    MOW_TEST_FORWARD(apply_damage)
    MOW_TEST_FORWARD(combat_event_world)
    MOW_TEST_FORWARD(configure_world_size)
    MOW_TEST_FORWARD(configure_theater_landmasses)
    MOW_TEST_FORWARD(block_civilian_area)
    MOW_TEST_FORWARD(queue_structure)
    MOW_TEST_FORWARD(queue_road)
    MOW_TEST_FORWARD(add_public_road)
    MOW_TEST_FORWARD(create_faction_base)
    MOW_TEST_FORWARD(initialize_faction)
    MOW_TEST_FORWARD(create_unit_with_type)
    MOW_TEST_FORWARD(set_unit_cap_per_player)
    MOW_TEST_FORWARD(set_unit_faction)
    MOW_TEST_FORWARD(enable_ai)
    MOW_TEST_FORWARD(track_player_intelligence)
    MOW_TEST_FORWARD(track_players_intelligence)
    MOW_TEST_FORWARD(record_world_summary)
    MOW_TEST_FORWARD(play_back_commands)
    bool begin_control_point_battle(const std::vector<ControlPointDefinition>& points, FactionId player, FactionId enemy,
                                    uint32_t hold_duration_ticks) const {
        return simulation.begin_control_point_battle(points, player, enemy, hold_duration_ticks);
    }
    MOW_TEST_FORWARD(configure_reinforcement_delivery)
    MOW_TEST_FORWARD(select_reinforcement_delivery_zone)
    MOW_TEST_FORWARD(request_reinforcement_delivery)
    MOW_TEST_FORWARD(set_reinforcement_resources)
    MOW_TEST_FORWARD(set_delivery_rule)
    MOW_TEST_FORWARD(set_forces_by_transport)
    MOW_TEST_FORWARD(set_ground_fuel_burn)
    MOW_TEST_FORWARD(set_landing_zone)
    MOW_TEST_FORWARD(order_unit)
    MOW_TEST_FORWARD(order_delivery)
    MOW_TEST_FORWARD(configure_transport_route)
    MOW_TEST_FORWARD(order_delivery_via)
    MOW_TEST_FORWARD(order_paradrop)
    MOW_TEST_FORWARD(order_sea_delivery)
    MOW_TEST_FORWARD(order_naval_unit)
    MOW_TEST_FORWARD(add_port)
    MOW_TEST_FORWARD(begin_match)
    bool configure_key_site_victory(const std::vector<EntityId>& sites, int required, uint32_t hold_ticks) const {
        return simulation.configure_key_site_victory(sites, required, hold_ticks);
    }
    MOW_TEST_FORWARD(request_fuel_shipment)
    MOW_TEST_FORWARD(request_sea_fuel_shipment)
    MOW_TEST_FORWARD(assign_fuel_depot)
    MOW_TEST_FORWARD(assign_material_site)
};

#undef MOW_TEST_FORWARD

inline SimulationTestAccess test_access(Simulation& simulation) { return {simulation}; }

}  // namespace rts
