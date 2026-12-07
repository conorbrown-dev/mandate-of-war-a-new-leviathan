#include "simulation/number_types.hpp"
#include "combat/air_domain.hpp"
#include "combat/shell_system.hpp"
#include "simulation/presentation_events.hpp"
#include <algorithm>

#include "spatial/spatial_grid.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/faction.hpp"
#include "combat/engagement_altitude.hpp"
#include "combat/legacy_timing.hpp"
#include "mow/sim/ticks.hpp"
#include "simulation/motion_math.hpp"

namespace rts::combat {

namespace {
void check_impact(Projectile& p, SpatialGrid& spatial_grid, ComponentManager& component_manager,
                  const presentation::CombatEventWorld* report, std::vector<EntityId>& entities);
void apply_shell_damage(EntityId entity_id, Amount damage, ComponentManager& component_manager,
                        const presentation::CombatEventWorld* report);
}  // namespace

void spawn_shell(ProjectileState& state, Fixed x, Fixed y, Fixed vel_x, Fixed vel_y,
                 Fixed speed, Amount damage, Fixed aoe_radius,
                              std::uint32_t lifetime_ticks, FactionId faction_id,
                              bool hits_ground, bool hits_air,
                              Fixed max_target_altitude) {
    if (state.projectiles.size() >= state.max_projectiles) {
        return;
    }
    
    Projectile p{};
    p.id = static_cast<EntityId>(state.projectiles.size());
    p.x = x;
    p.y = y;
    
    p.faction_id = faction_id;
    p.hits_ground = hits_ground;
    p.hits_air = hits_air;
    p.max_target_altitude = max_target_altitude;
    
    const Fixed mag = motion::length(vel_x, vel_y);
    if (mag > Fixed::zero()) {
        p.vel_x = combat::held_single(vel_x * speed / mag);
        p.vel_y = combat::held_single(vel_y * speed / mag);
    } else {
        p.vel_x = speed;
        p.vel_y = Fixed::zero();
    }

    p.speed = speed;
    p.damage = damage;
    p.aoe_radius = aoe_radius;
    p.age_ticks = 0;
    p.lifetime_ticks = lifetime_ticks;
    p.active = true;

    state.projectiles.push_back(p);
    ++state.total_spawned;
}

void shell_system(ProjectileState& state, SpatialGrid& spatial_grid, ComponentManager& component_manager,
                  const presentation::CombatEventWorld* report) {
    const Fixed tick_ms = Fixed::from_int(mow::sim::kTickMilliseconds);
    const Fixed zero = Fixed::zero(), one = Fixed::one(), two = Fixed::from_int(2);
    const Fixed smallest_radius = Fixed::from_ratio(1, 2);
    // One buffer for every query this tick.
    std::vector<EntityId> candidates;

    for (auto& p : state.projectiles) {
        if (!p.active) continue;

        ++p.age_ticks;

        if (p.age_ticks >= p.lifetime_ticks) {
            p.active = false;
            continue;
        }

        const Fixed old_x = p.x, old_y = p.y;
        // Worked from milliseconds: 200 m/s for 50 ms is exactly 10 m.
        const Fixed thousand = Fixed::from_int(1000);
        const Fixed dx = p.vel_x * tick_ms / thousand, dy = p.vel_y * tick_ms / thousand;
        const Fixed length_sq = dx * dx + dy * dy;
        const Fixed radius = mow::sim::max(smallest_radius, p.aoe_radius);
        // The circle round this step is taken at single precision, as it always was: a hull just on
        // its edge is in or out by the last millimetre.
        spatial_grid.query_in_region(combat::held_single(old_x + dx / two),
                                     combat::held_single(old_y + dy / two),
                                     combat::held_single(motion::length(dx, dy) / two + radius), candidates);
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
            const Fixed ox = old_x - position->x, oy = old_y - position->y;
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
        p.x = combat::held_single(old_x + dx * travel);
        p.y = combat::held_single(old_y + dy * travel);
        if (impact <= one) check_impact(p, spatial_grid, component_manager, report, candidates);
    }
    std::erase_if(state.projectiles, [](const Projectile& p) { return !p.active; });
}

namespace {

void check_impact(Projectile& p, SpatialGrid& spatial_grid, ComponentManager& component_manager,
                  const presentation::CombatEventWorld* report, std::vector<EntityId>& entities) {
    const Fixed radius = mow::sim::max(Fixed::from_ratio(1, 2), p.aoe_radius) + Fixed::from_ratio(1, 1000);
    spatial_grid.query_in_region(p.x, p.y, combat::held_single(radius), entities);

    bool hit_enemy = false;
    for (auto entity_id : entities) {
        auto* pos = component_manager.get_component<Position>(entity_id);
        if (!pos) continue;

        const bool inside = motion::within(p.x - pos->x, p.y - pos->y, radius);

        if (inside && engagement_altitude(entity_id, component_manager) <= p.max_target_altitude) {
            auto* entity_faction = component_manager.get_component<Faction>(entity_id);
            if ((!entity_faction || entity_faction->faction_id != p.faction_id) &&
                weapon_reaches(p.hits_ground, p.hits_air, is_air_target(component_manager, entity_id))) {
                apply_shell_damage(entity_id, p.damage, component_manager, report);
                hit_enemy = true;
            }
        }
    }

    if (hit_enemy) {
        p.active = false;
    }
}

void apply_shell_damage(EntityId entity_id, Amount damage, ComponentManager& component_manager,
                                     const presentation::CombatEventWorld* report) {
    auto* health = component_manager.get_component<Health>(entity_id);
    if (health) {
        if (report && !health->is_dead && damage > Amount::zero())
            presentation::record_combat_event(*report, CombatEventKind::HIT, entity_id);
        health->current -= damage;
        if (health->current <= Amount::zero()) {
            health->current = Amount::zero();
            health->is_dead = true;
        }
    }
}

}  // namespace

void clear_shells(ProjectileState& state) {
    state.projectiles.clear();
    state.total_spawned = 0;
}

std::size_t active_shell_count(const ProjectileState& state) {
    size_t count = 0;
    for (const auto& p : state.projectiles) {
        if (p.active) count++;
    }
    return count;
}

}  // namespace rts::combat
