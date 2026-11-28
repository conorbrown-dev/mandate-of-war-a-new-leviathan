#pragma once

#include <memory>
#include <vector>
#include <cstdint>
#include "simulation/number_types.hpp"
#include "combat/presentation_event.hpp"

#include "combat/projectile_state.hpp"
#include "ecs/component_manager.hpp"
#include "ecs/components/factions.hpp"
#include "logistics/logistics.hpp"
#include "ecs/components/weapon.hpp"

namespace rts {

class SpatialGrid;
namespace presentation { struct CombatEventWorld; }

class ProjectileManager {
public:
    explicit ProjectileManager(size_t max_projectiles = 1000);
    // Bound to the world's shells, which are as they are.
    explicit ProjectileManager(ProjectileState& state) : state_(state) {}

    // A shell leaving (x, y) toward (vel_x, vel_y) at `speed` metres a second, which expires on
    // the `lifetime_ticks`-th tick of its flight.
    void spawn(Fixed x, Fixed y, Fixed vel_x, Fixed vel_y, Fixed speed,
               Amount damage, Fixed aoe_radius, std::uint32_t lifetime_ticks, FactionId faction_id,
               bool hits_ground = true, bool hits_air = false,
               Fixed max_target_altitude = default_weapon_ceiling());
    
    // One tick. Hits are reported to `report`, if one is given.
    void update(SpatialGrid& spatial_grid, ComponentManager& component_manager,
                const presentation::CombatEventWorld* report = nullptr);
    
    void clear();
    
    const std::vector<Projectile>& projectiles() const { return state_.projectiles; }
    
    const ProjectileState& state() const { return state_; }
    ProjectileState& state() { return state_; }

    size_t active_count() const;
    size_t total_spawned() const { return state_.total_spawned; }

private:
    // The manager keeps no shells of its own; they are all in the state. It is bound to the
    // world's; one made by itself (as tests do) holds one for itself.
    std::unique_ptr<ProjectileState> own_;
    ProjectileState& state_;
    
    void check_impact(Projectile& p, SpatialGrid& spatial_grid, ComponentManager& component_manager,
                      const presentation::CombatEventWorld* report);
    void apply_damage(EntityId entity_id, Amount damage, ComponentManager& component_manager,
                      const presentation::CombatEventWorld* report);
};

} // namespace rts
