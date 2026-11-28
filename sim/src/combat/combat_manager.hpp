#pragma once

#include <cstdint>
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
namespace fog { struct SightView; }
namespace presentation { struct CombatEventWorld; }

// What one combat pass is given besides the units. In a match, `sight` is given while sides have
// to see what they shoot at (after begin_match), and `report` is where shots and hits are told to
// the view. Neither is kept.
struct CombatPass {
    const fog::SightView* sight = nullptr;
    const presentation::CombatEventWorld* report = nullptr;
};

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
    CombatManager(std::vector<EntityId>& damaged_entities, ProjectileState& shells)
        : projectile_manager_(shells), damaged_entities_(damaged_entities) {}

    // One tick. `pass` is what this pass reads of fog of war and where it reports to.
    void update(SpatialGrid& spatial_grid, ComponentManager& component_manager, const CombatPass& pass = {});
    
    void register_entity(EntityId entity);
    // Takes away the unit's shot and its order to attack.
    void unregister_entity(EntityId entity, ComponentManager& component_manager);
    void start_attack(EntityId shooter_id, EntityId target_id, ComponentManager& component_manager);
    
    ProjectileManager& projectile_manager() { return projectile_manager_; }
    const ProjectileManager& projectile_manager() const { return projectile_manager_; }
    
    std::vector<EntityId> damaged_entities() const { return damaged_entities_; }
    
private:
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
    // The manager keeps no state of its own that decides a match: a unit's shot and order are its
    // components (ecs/components/combat_orders.hpp), and the rest is bound to the world. One made by
    // itself (as tests do) holds one for itself. (The target index above is rebuilt from the
    // components for each pass.)
    std::unique_ptr<std::vector<EntityId>> own_;
    std::vector<EntityId>& damaged_entities_;

public:
    FireSolution find_target(
        Fixed shooter_x, Fixed shooter_y, Fixed view_range, FactionId faction,
        ComponentManager& component_manager,
        EntityId explicit_target = 0,
        bool hits_ground = true,
        bool hits_air = false,
        Fixed max_target_altitude = default_weapon_ceiling(),
        const fog::SightView* sight_rule = nullptr   // given, nothing the side cannot see is a target
    );
    
    FireSolution calculate_fire_solution(
        Fixed shooter_x, Fixed shooter_y, Fixed target_x, Fixed target_y,
        Fixed target_vel_x, Fixed target_vel_y, const Weapon& weapon
    );
    
    void resolve_fire(
        SpatialGrid& spatial_grid, ComponentManager& component_manager, const CombatPass& pass = {}
    );
};

} // namespace rts
