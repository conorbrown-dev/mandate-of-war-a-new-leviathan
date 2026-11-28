#pragma once
// FogOfWar: what a side can see now. Read-only questions over the sight grids and, in a match
// that has none (no begin_match), over the units' own sensor ranges.

#include <vector>

#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"
#include "simulation/world_state.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::fog {

// What a sight question reads.
struct SightView {
    const SightState& sight;
    const CombatObservers& observers;
    const EntityManager& entities;
    const ComponentManager& components;
    const SpatialGrid& spatial;
};

bool is_airborne(const ComponentManager& components, EntityId entity);
bool is_watched(const SightView& view, FactionId faction, EntityId entity, Fixed x, Fixed y);
bool has_unit_near(const SightView& view, FactionId faction, Fixed x, Fixed y, Fixed radius);
bool is_visible_to(const SightView& view, FactionId faction, EntityId target);
EntityId find_nearest_visible_enemy(const SightView& view, FactionId faction, Fixed from_x, Fixed from_y, Fixed max_range);
bool is_position_visible_to(const SightView& view, FactionId faction, Fixed x, Fixed y);
std::vector<EntityId> seen_enemies(const SightView& view, FactionId faction);

}  // namespace rts::fog
