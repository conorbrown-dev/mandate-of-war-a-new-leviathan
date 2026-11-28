#pragma once
// FogOfWar: what a side can see now. Read-only questions over the sight grids and, in a match
// that has none (no begin_match), over the units' own sensor ranges.

#include <vector>

#include "ecs/component_manager.hpp"
#include "ecs/components/aircraft.hpp"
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

// These two are in the header so that the hot sight loops can inline them.
// In the air: flying, landing or taking off.
inline bool is_airborne(const ComponentManager& components, EntityId entity) {
    const auto* aircraft = components.get_component<Aircraft>(entity);
    return aircraft && aircraft->status != Aircraft::Status::ON_GROUND && aircraft->status != Aircraft::Status::CRASHED;
}
// Whether the side sees the unit's own place: in the sky for one in the air.
inline bool is_watched(const SightView& view, FactionId faction, EntityId entity, Fixed x, Fixed y) {
    return is_airborne(view.components, entity) ? view.sight.vision.visible_in_sky(faction, x, y) : view.sight.vision.visible(faction, x, y);
}
bool has_unit_near(const SightView& view, FactionId faction, Fixed x, Fixed y, Fixed radius);
bool is_visible_to(const SightView& view, FactionId faction, EntityId target);
EntityId find_nearest_visible_enemy(const SightView& view, FactionId faction, Fixed from_x, Fixed from_y, Fixed max_range);
bool is_position_visible_to(const SightView& view, FactionId faction, Fixed x, Fixed y);
std::vector<EntityId> seen_enemies(const SightView& view, FactionId faction);

}  // namespace rts::fog
