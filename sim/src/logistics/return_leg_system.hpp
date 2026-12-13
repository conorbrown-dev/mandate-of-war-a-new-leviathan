#pragma once
// Logistics: system "return_legs". A return order hands an aircraft's motion to recovery guidance
// until touchdown: it flies a step home and asks to land.
#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"
#include "logistics/logistics.hpp"
#include "logistics/vtol_return.hpp"

namespace rts::air {

struct ReturnLegWorld {
    ComponentManager& components;
    const EntityManager& entities;
    air::LogisticsWorld logistics;
    const TerritoryState& territory;
    ProductionState& production;
    const Terrain& terrain;
};

void return_leg_system(const ReturnLegWorld& w);

}  // namespace rts::air
