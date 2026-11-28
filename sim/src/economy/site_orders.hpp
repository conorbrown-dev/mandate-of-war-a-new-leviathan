#pragma once
// Economy: orders on resource sites and depots, and the scenario's first holders.
#include "ecs/component_manager.hpp"
#include "movement/movement_orders.hpp"
#include "production/production_manager.hpp"
#include "simulation/world_state.hpp"

namespace rts::economy {

// What a harvest order writes: the unit's one errand, its move, and an extractor on a new site.
struct HarvestOrderWorld {
    ProductionManager& production;
    const ComponentManager& components;
    FuelState& fuel;
    SiteState& sites;
    movement::MovementWorld movement;
};

void harvest_resource(const HarvestOrderWorld& w, EntityId entity, Fixed at_x, Fixed at_y);
bool destroy_resource_site(ProductionManager& production, const ComponentManager& components, EntityId entity,
                           Fixed at_x, Fixed at_y);
bool assign_fuel_depot(ProductionManager& production, EntityId depot, FactionId holder);
bool assign_material_site(ProductionManager& production, EntityId site, FactionId holder);

}  // namespace rts::economy
