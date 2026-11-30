#pragma once
// Combat: system "combat". In a match with no sight grids it first lists each side's observers,
// which sight asks while the weapons are choosing, then runs targeting, firing and shells.
#include "combat/fire_pass.hpp"
#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"
#include "simulation/world_state.hpp"
#include "simulation/presentation_events.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::combat {

struct CombatSystemWorld {
    ProjectileState& shells;
    TargetIndex& targets;                     // scratch for the fire pass
    SpatialGrid& spatial;
    ComponentManager& components;
    const EntityManager& entities;
    const SightState& sight;
    CombatObservers& observers;
    fog::SightView view;                      // the match's sight, asked while it is on
    presentation::CombatEventWorld events;    // where shots and hits are told to the view
};

void combat_system(const CombatSystemWorld& w);

}  // namespace rts::combat
