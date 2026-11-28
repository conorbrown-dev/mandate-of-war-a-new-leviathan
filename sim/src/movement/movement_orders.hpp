#pragma once
// Orders/movement: giving, queueing, ending and stopping a unit's move. The player's commands,
// the AI's and the systems that send a unit somewhere all go through these.

#include <cstddef>
#include <vector>

#include "combat/combat_manager.hpp"
#include "ecs/component_manager.hpp"
#include "ecs/components/territorial_control.hpp"
#include "logistics/logistics.hpp"
#include "mow/sim/trig.hpp"
#include "pathfinding/pathfinding.hpp"
#include "simulation/order_state.hpp"
#include "simulation/world_state.hpp"

namespace rts::movement {

// Most waypoints one unit may hold, counting its current destination.
inline constexpr std::size_t kMaxMoveWaypoints = 32;

// What giving a unit a move order reads and writes. A parked aircraft is launched through
// logistics, and takes off from a strategic airfield of the territory.
struct MovementWorld {
    ComponentManager& components;
    OrderState& orders;
    NavigationGrids& grids;
    LogisticsManager& logistics;
    const TerritorialControlManager& territory;
};

// The grid a unit finds its way on: air, sea or ground by what it is.
const Pathfinding& navigation_for(const ComponentManager& components, const NavigationGrids& grids, EntityId entity);
inline Pathfinding& navigation_for(const ComponentManager& components, NavigationGrids& grids, EntityId entity) {
    return const_cast<Pathfinding&>(navigation_for(components, static_cast<const NavigationGrids&>(grids), entity));
}
bool nearest_friendly_airfield(const TerritorialControlManager& territory, FactionId faction, Fixed x, Fixed y,
                               Fixed& ax, Fixed& ay);
bool assign_move_target(const MovementWorld& w, EntityId entity, Fixed x, Fixed y, Fixed route_x, Fixed route_y);
void move_unit(const MovementWorld& w, EntityId entity, Fixed x, Fixed y);
void move_unit_with_route(const MovementWorld& w, EntityId entity, Fixed x, Fixed y, Fixed route_x, Fixed route_y);
bool queue_unit_move_with_route(const MovementWorld& w, EntityId entity, Fixed x, Fixed y, Fixed route_x, Fixed route_y);
void move_units_formation(const MovementWorld& w, const std::vector<EntityId>& entities, Fixed center_x, Fixed center_y,
                          Fixed spacing, bool queued);
void complete_move(const MovementWorld& w, EntityId entity);
void stop_unit(OrderState& orders, CombatManager& combat, ComponentManager& components, EntityId entity);
mow::sim::Angle unit_heading(const OrderState& orders, const ComponentManager& components, EntityId entity);

}  // namespace rts::movement
