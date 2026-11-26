#include "simulation/coord.hpp"
#include "combat/air_domain.hpp"
#include "combat/projectile_manager.hpp"
#include <algorithm>

#include "spatial/spatial_grid.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/faction.hpp"
#include "combat/engagement_altitude.hpp"
#include "combat/legacy_timing.hpp"
#include "mow/sim/ticks.hpp"
#include "simulation/motion_math.hpp"

namespace rts {

ProjectileManager::ProjectileManager(size_t max_projectiles) {
    state_.max_projectiles = max_projectiles;
}

void ProjectileManager::spawn(Coord x, Coord y, Coord vel_x, Coord vel_y,
                              Coord speed, Coord damage, Coord aoe_radius,
                              Coord max_lifetime, FactionId faction_id,
                              bool hits_ground, bool hits_air,
                              Coord max_target_altitude) {
    if (state_.projectiles.size() >= state_.max_projectiles) {
        return;
    }
    
    Projectile p{};
    p.id = static_cast<EntityId>(state_.projectiles.size());
    p.x = x;
    p.y = y;
    
    p.faction_id = faction_id;
    p.hits_ground = hits_ground;
    p.hits_air = hits_air;
    p.max_target_altitude = max_target_altitude;
    
    const Fixed along_x = to_fixed(vel_x), along_y = to_fixed(vel_y), pace = to_fixed(speed);
    const Fixed mag = motion::length(along_x, along_y);
    if (mag > Fixed::zero()) {
        p.vel_x = to_coord(along_x * pace / mag);
        p.vel_y = to_coord(along_y * pace / mag);
    } else {
        p.vel_x = speed;
        p.vel_y = 0;
    }

    p.speed = speed;
    p.damage = damage;
    p.aoe_radius = aoe_radius;
    p.age_ticks = 0;
    p.lifetime_ticks = combat::lifetime_ticks(max_lifetime);
    p.active = true;

    state_.projectiles.push_back(p);
    ++state_.total_spawned;
}

void ProjectileManager::update(Coord delta_ms, SpatialGrid& spatial_grid, ComponentManager& component_manager) {
    const Fixed elapsed_ms = to_fixed(delta_ms);
    const uint32_t ticks_passed = delta_ms > 0 ? static_cast<uint32_t>(delta_ms) / mow::sim::kTickMilliseconds : 0;
    const Fixed zero = Fixed::zero(), one = Fixed::one(), two = Fixed::from_int(2);
    const Fixed smallest_radius = Fixed::from_ratio(1, 2);

    for (auto& p : state_.projectiles) {
        if (!p.active) continue;

        p.age_ticks += ticks_passed;

        if (p.age_ticks >= p.lifetime_ticks) {
            p.active = false;
            continue;
        }

        const Fixed old_x = to_fixed(p.x), old_y = to_fixed(p.y);
        // Worked from milliseconds: 200 m/s for 50 ms is exactly 10 m.
        const Fixed thousand = Fixed::from_int(1000);
        const Fixed dx = to_fixed(p.vel_x) * elapsed_ms / thousand, dy = to_fixed(p.vel_y) * elapsed_ms / thousand;
        const Fixed length_sq = dx * dx + dy * dy;
        const Fixed radius = mow::sim::max(smallest_radius, to_fixed(p.aoe_radius));
        const auto candidates = spatial_grid.query_in_region(
            to_coord(old_x + dx / two), to_coord(old_y + dy / two), to_coord(motion::length(dx, dy) / two + radius));
        const Fixed never = two;
        Fixed impact = never;   // how far along this step the first hull is met, 0 to 1
        for (auto id : candidates) {
            const auto* owner = component_manager.get_component<Faction>(id);
            const auto* health = component_manager.get_component<Health>(id);
            const auto* position = component_manager.get_component<Position>(id);
            if (!position || !health || health->is_dead || (owner && owner->faction_id==p.faction_id)) continue;
            // A shot only meets what is in its own domain: a shell passes under a jet,
            // and a gun that reaches 15 km passes under strategic recon at 24 km.
            if (!weapon_reaches(p.hits_ground, p.hits_air, is_air_target(component_manager, id)) ||
                engagement_altitude(id, component_manager) > p.max_target_altitude) continue;
            const Fixed ox = old_x - to_fixed(position->x), oy = old_y - to_fixed(position->y);
            if (motion::within(ox, oy, radius)) { impact = zero; break; }
            if (length_sq <= zero) continue;
            const Fixed c = ox * ox + oy * oy - radius * radius;
            const Fixed b = ox * dx + oy * dy;
            const Fixed discriminant = b * b - length_sq * c;
            if (discriminant < zero) continue;
            const Fixed t = (-b - mow::sim::sqrt(discriminant)) / length_sq;
            if (t >= zero && t <= one) impact = mow::sim::min(impact, t);
        }
        const Fixed travel = mow::sim::min(impact, one);
        p.x = to_coord(old_x + dx * travel);
        p.y = to_coord(old_y + dy * travel);
        if (impact <= one) check_impact(p, spatial_grid, component_manager);
    }
    std::erase_if(state_.projectiles, [](const Projectile& p) { return !p.active; });
}

void ProjectileManager::check_impact(Projectile& p, SpatialGrid& spatial_grid, ComponentManager& component_manager) {
    const Fixed radius = mow::sim::max(Fixed::from_ratio(1, 2), to_fixed(p.aoe_radius)) + Fixed::from_ratio(1, 1000);
    auto entities = spatial_grid.query_in_region(p.x, p.y, to_coord(radius));

    bool hit_enemy = false;
    for (auto entity_id : entities) {
        auto* pos = component_manager.get_component<Position>(entity_id);
        if (!pos) continue;

        const bool inside = motion::within(to_fixed(p.x) - to_fixed(pos->x), to_fixed(p.y) - to_fixed(pos->y), radius);

        if (inside && engagement_altitude(entity_id, component_manager) <= p.max_target_altitude) {
            auto* entity_faction = component_manager.get_component<Faction>(entity_id);
            if ((!entity_faction || entity_faction->faction_id != p.faction_id) &&
                weapon_reaches(p.hits_ground, p.hits_air, is_air_target(component_manager, entity_id))) {
                apply_damage(entity_id, p.damage, component_manager);
                hit_enemy = true;
            }
        }
    }

    if (hit_enemy) {
        p.active = false;
    }
}

void ProjectileManager::apply_damage(EntityId entity_id, Coord damage, ComponentManager& component_manager) {
    auto* health = component_manager.get_component<Health>(entity_id);
    if (health) {
        if (event_sink_ && !health->is_dead && damage > 0.0f)
            event_sink_(CombatEventKind::HIT, entity_id, 0.0f, 0.0f);
        health->current -= damage;
        if (health->current <= 0.0f) {
            health->current = 0.0f;
            health->is_dead = true;
        }
    }
}

void ProjectileManager::clear() {
    state_.projectiles.clear();
    state_.total_spawned = 0;
}

size_t ProjectileManager::active_count() const {
    size_t count = 0;
    for (const auto& p : state_.projectiles) {
        if (p.active) count++;
    }
    return count;
}

} // namespace rts
