#pragma once
// Combat: system "combat". In a match with no sight grids it first lists each side's observers,
// which sight asks while the weapons are choosing, then runs targeting, firing and shells.
#include "combat/combat_manager.hpp"
#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"
#include "simulation/world_state.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::combat {

struct CombatSystemWorld {
    CombatManager& combat;
    SpatialGrid& spatial;
    ComponentManager& components;
    const EntityManager& entities;
    const SightState& sight;
    CombatObservers& observers;
};

void combat_system(const CombatSystemWorld& w);

}  // namespace rts::combat
