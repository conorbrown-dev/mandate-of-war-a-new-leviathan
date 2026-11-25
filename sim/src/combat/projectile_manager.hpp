#pragma once

#include <vector>
#include "combat/presentation_event.hpp"

#include "combat/projectile_state.hpp"
#include "ecs/component_manager.hpp"
#include "ecs/components/factions.hpp"
#include "logistics/logistics.hpp"
#include "ecs/components/weapon.hpp"

namespace rts {

class SpatialGrid;

class ProjectileManager {
public:
    explicit ProjectileManager(size_t max_projectiles = 1000);

    void spawn(float x, float y, float vel_x, float vel_y, float speed,
               float damage, float aoe_radius, float max_lifetime, FactionId faction_id,
               bool hits_ground = true, bool hits_air = false,
               float max_target_altitude = DEFAULT_WEAPON_CEILING_METERS);
    
    void update(float delta_ms);
    void update(float delta_ms, SpatialGrid& spatial_grid, ComponentManager& component_manager);
    
    void clear();
    void set_event_sink(CombatEventSink sink) { event_sink_ = std::move(sink); }
    
    const std::vector<Projectile>& projectiles() const { return state_.projectiles; }
    
    const ProjectileState& state() const { return state_; }
    ProjectileState& state() { return state_; }

    size_t active_count() const;
    size_t total_spawned() const { return state_.total_spawned; }

private:
    CombatEventSink event_sink_;
    // The manager keeps no shells of its own; they are all in the state.
    ProjectileState state_;
    
    void check_impact(Projectile& p, SpatialGrid& spatial_grid, ComponentManager& component_manager);
    void apply_damage(EntityId entity_id, float damage, ComponentManager& component_manager);
};

} // namespace rts
