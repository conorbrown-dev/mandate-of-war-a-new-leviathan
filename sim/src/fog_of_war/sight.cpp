#include "fog_of_war/sight.hpp"

#include <algorithm>

#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/naval_vessel.hpp"
#include "ecs/components/weapon.hpp"
#include "simulation/motion_math.hpp"

namespace rts::fog {

// Whether the side has a unit on the ground within the radius.
bool has_unit_near(const SightView& view, FactionId faction, Fixed x, Fixed y, Fixed radius) {
    for (const auto entity : view.spatial.query_in_region(x, y, radius)) {
        const auto* owner = view.components.get_component<Faction>(entity);
        const auto* position = view.components.get_component<Position>(entity);
        if (!owner || owner->faction_id != faction || !position || is_airborne(view.components, entity)) continue;
        if (motion::within(position->x - x, position->y - y, radius)) return true;
    }
    return false;
}

Fixed submerged_detection_range(const ComponentManager& components, EntityId entity) {
    if (!components.get_component<NavalVessel>(entity)) return Fixed::zero();
    const auto* data = components.get_component<UnitData>(entity);
    if (!data) return Fixed::zero();
    const auto& prototypes = get_unit_prototypes();
    const auto found = prototypes.find(static_cast<UnitType>(data->unit_type));
    return found == prototypes.end() ? Fixed::zero() : found->second.submerged_detection_range;
}

bool is_visible_to(const SightView& view, FactionId faction, EntityId target) {
    const auto* position = view.components.get_component<Position>(target);
    const auto* hp = view.components.get_component<Health>(target);
    if (!position || !hp || hp->is_dead || hp->current <= Amount::zero()) return false;
    if (view.sight.active) return is_watched(view, faction, target, position->x, position->y);
    return is_position_visible_to(view, faction, position->x, position->y) &&
           is_heard(view, faction, target, position->x, position->y);
}

EntityId find_nearest_visible_enemy(const SightView& view, FactionId faction, Fixed from_x, Fixed from_y,
                                    Fixed max_range) {
    EntityId nearest = 0;
    // The distance to beat: the range itself, then the nearest enemy found. Compared exactly.
    Fixed best_x = mow::sim::min(mow::sim::max(max_range, Fixed::zero()), Fixed::from_int(40000));
    Fixed best_y;
    
    for (auto enemy : view.spatial.query_in_region(from_x, from_y, max_range)) {
        const auto* enemy_faction = view.components.get_component<Faction>(enemy);
        const auto* health = view.components.get_component<Health>(enemy);
        if (!enemy_faction || !health || health->is_dead || health->current <= Amount::zero()) continue;
        if (enemy_faction->faction_id == faction) continue;
        
        const auto* position = view.components.get_component<Position>(enemy);
        if (!position) continue;
        
        const Fixed dx = position->x - from_x, dy = position->y - from_y;
        if (motion::squared_less(dx, dy, best_x, best_y) &&
            (view.sight.active ? is_watched(view, faction, enemy, position->x, position->y)
                               : is_heard(view, faction, enemy, position->x, position->y))) {
            best_x = dx;
            best_y = dy;
            nearest = enemy;
        }
    }
    return nearest;
}

bool is_position_visible_to(const SightView& view, FactionId faction, Fixed x, Fixed y) {
    if (view.sight.active) return view.sight.vision.visible(faction, x, y);
    // Whether (x, y) lies within `reach` of a point.
    const auto reaches = [at_x = x, at_y = y](Fixed from_x, Fixed from_y, Fixed reach) {
        return motion::within(from_x - at_x, from_y - at_y, reach);
    };
    for (const auto& source : view.sight.sources) {
        if (source.faction == faction && reaches(source.x, source.y, source.radius)) return true;
    }
    // Whether a unit that is alive looks far enough to see the spot. Legacy untyped benchmark
    // units have no sensor and look as far as their weapon reaches.
    const auto looks_this_far = [&](EntityId observer) {
        const auto* health = view.components.get_component<Health>(observer);
        const auto* sensor = view.components.get_component<UnitData>(observer);
        const auto* weapon = view.components.get_component<Weapon>(observer);
        const auto* origin = view.components.get_component<Position>(observer);
        if (!health || health->is_dead || health->current <= Amount::zero() || !origin) return false;
        const Fixed range = sensor ? sensor->view_range : (weapon ? weapon->range : Fixed::zero());
        return range > Fixed::zero() && reaches(origin->x, origin->y, range);
    };
    if (view.observers.active) {
        const size_t index = static_cast<size_t>(faction);
        if (index >= view.observers.by_side.size()) return false;
        for (const auto observer : view.observers.by_side[index]) {
            if (looks_this_far(observer)) return true;
        }
        return false;
    }
    for (auto observer : view.entities.get_entities()) {
        const auto* owner = view.components.get_component<Faction>(observer);
        if (owner && owner->faction_id == faction && looks_this_far(observer)) return true;
    }
    return false;
}

std::vector<EntityId> seen_enemies(const SightView& view, FactionId faction) {
    std::vector<EntityId> seen;
    for (const auto entity : view.entities.get_entities()) {
        const auto* owner = view.components.get_component<Faction>(entity);
        const auto* position = view.components.get_component<Position>(entity);
        const auto* health = view.components.get_component<Health>(entity);
        if (!owner || !position || owner->faction_id == faction || (health && health->is_dead)) continue;
        if (is_watched(view, faction, entity, position->x, position->y)) seen.push_back(entity);
    }
    std::sort(seen.begin(), seen.end());   // total-order: entity ids are unique
    return seen;
}

}  // namespace rts::fog
