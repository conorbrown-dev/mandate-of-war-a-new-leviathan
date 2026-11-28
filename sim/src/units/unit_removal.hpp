#pragma once
// Units: taking one out of the match, with everything that names it as an order or a plan.

#include "combat/combat_manager.hpp"
#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"
#include "logistics/logistics.hpp"
#include "production/production_manager.hpp"
#include "simulation/order_state.hpp"
#include "simulation/presentation_events.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::units {

struct UnitRemovalWorld {
    EntityManager& entities;
    ComponentManager& components;
    SpatialGrid& spatial;
    OrderState& orders;
    ProductionManager& production;
    CombatManager& combat;
    LogisticsManager& logistics;
    presentation::CombatEventWorld events;
};

void destroy_unit(const UnitRemovalWorld& w, EntityId entity);

}  // namespace rts::units
