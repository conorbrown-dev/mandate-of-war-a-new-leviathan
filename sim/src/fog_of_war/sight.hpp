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
bool has_unit_near(const SightView& view, FactionId faction, Fixed x, Fixed y, Fixed radius);
// A submerged submarine's detection range in metres (its unit data's submerged_detection_range);
// zero for every unit that is not a submarine.
Fixed submerged_detection_range(const ComponentManager& components, EntityId entity);
// Whether the side finds the boat if it is a submerged submarine: one of the side's own ships or
// ground units is within its detection range. Aircraft and radar never find one. Always true for
// any other unit.
inline bool is_heard(const SightView& view, FactionId faction, EntityId entity, Fixed x, Fixed y) {
    const Fixed range = submerged_detection_range(view.components, entity);
    return range <= Fixed::zero() || has_unit_near(view, faction, x, y, range);
}
// Whether the side sees the unit's own place: in the sky for one in the air. A submerged
// submarine must also be heard.
inline bool is_watched(const SightView& view, FactionId faction, EntityId entity, Fixed x, Fixed y) {
    if (is_airborne(view.components, entity)) return view.sight.vision.visible_in_sky(faction, x, y);
    return view.sight.vision.visible(faction, x, y) && is_heard(view, faction, entity, x, y);
}
bool is_visible_to(const SightView& view, FactionId faction, EntityId target);
EntityId find_nearest_visible_enemy(const SightView& view, FactionId faction, Fixed from_x, Fixed from_y, Fixed max_range);
bool is_position_visible_to(const SightView& view, FactionId faction, Fixed x, Fixed y);
std::vector<EntityId> seen_enemies(const SightView& view, FactionId faction);

}  // namespace rts::fog
