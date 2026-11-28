#pragma once

#include <map>
#include <set>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "ecs/component_manager.hpp"
#include "combat/combat_state.hpp"
#include "combat/projectile_manager.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/weapon.hpp"
#include "simulation/number_types.hpp"

namespace rts {

class SpatialGrid;
class ComponentManager;

struct InterceptSolution {
    Fixed aim_x;
    Fixed aim_y;
    Fixed time_to_impact;   // seconds
    bool valid;
};

class InterceptCalculator {
public:
    InterceptSolution calculate_intercept(
        Fixed shooter_x, Fixed shooter_y, Fixed projectile_speed,
        Fixed target_x, Fixed target_y, Fixed target_vel_x, Fixed target_vel_y
    );
};

class CombatManager {
public:
    CombatManager();
    CombatManager(CombatState& state, ProjectileState& shells) : projectile_manager_(shells), state_(state) {}

    using SightCheck = std::function<bool(FactionId, EntityId)>;
    // Set during a match so nothing fires at a target its side cannot see.
    void set_sight_check(SightCheck check) { sight_check_ = std::move(check); }
    void update(SpatialGrid& spatial_grid, ComponentManager& component_manager);   // one tick
    
    void register_entity(EntityId entity);
    void unregister_entity(EntityId entity);
    void start_attack(EntityId shooter_id, EntityId target_id, ComponentManager& component_manager);
    
    ProjectileManager& projectile_manager() { return projectile_manager_; }
    const ProjectileManager& projectile_manager() const { return projectile_manager_; }
    
    std::vector<EntityId> damaged_entities() const { return state_.damaged_entities; }
    
    void reset();
    void set_event_sink(CombatEventSink sink) {
        event_sink_ = std::move(sink);
        projectile_manager_.set_event_sink(event_sink_);
    }
    
private:
    SightCheck sight_check_;
    CombatEventSink event_sink_;
    // Live targets for one fire pass, laid out by cell so a volley does not pay
    // a spatial-grid query plus component lookups for every nearby unit.
    struct TargetCandidate {
        EntityId id;
        Fixed x, y;
        FactionId faction;
        bool in_air = false;
        Fixed altitude;
    };
    // How many whole target cells `offset` spans, rounded down.
    int64_t floor_cells(Fixed offset) const;
    void build_target_index(const std::vector<EntityId>& entities, ComponentManager& component_manager);
    std::vector<TargetCandidate> target_candidates_;
    std::vector<TargetCandidate> target_sort_buffer_;
    std::vector<uint32_t> target_cell_starts_;
    std::vector<uint32_t> target_cell_cursor_;
    Fixed target_min_x_, target_min_y_, target_cell_size_ = Fixed::one();
    int target_columns_ = 0, target_rows_ = 0;

    ProjectileManager projectile_manager_;
    InterceptCalculator intercept_calculator_;
    // The manager keeps no state of its own that decides a match. It is bound to the world's; one
    // made by itself (as tests do) holds one for itself. (The target index above is rebuilt from
    // the components for each pass.)
    std::unique_ptr<CombatState> own_;
    CombatState& state_;

public:
    const CombatState& state() const { return state_; }
    CombatState& state() { return state_; }
    const std::set<EntityId>& explicit_attack_targets() const { return state_.explicit_attack_targets; }
    std::map<EntityId, FireSolution>& pending_fire() { return state_.pending_fire; }
    const std::map<EntityId, FireSolution>& pending_fire() const { return state_.pending_fire; }
    
    FireSolution find_target(
        Fixed shooter_x, Fixed shooter_y, Fixed view_range, FactionId faction,
        ComponentManager& component_manager,
        EntityId explicit_target = 0,
        bool hits_ground = true,
        bool hits_air = false,
        Fixed max_target_altitude = default_weapon_ceiling()
    );
    
    FireSolution calculate_fire_solution(
        Fixed shooter_x, Fixed shooter_y, Fixed target_x, Fixed target_y,
        Fixed target_vel_x, Fixed target_vel_y, const Weapon& weapon
    );
    
    void resolve_fire(
        SpatialGrid& spatial_grid, ComponentManager& component_manager
    );
};

} // namespace rts
