#pragma once
// Combat: choosing targets and firing, one pass a tick. The functions take the world they read
// and write; a unit's shot and its order to attack are its components
// (ecs/components/combat_orders.hpp), and the shells are the world's (combat/shell_system.hpp).

#include <cstdint>
#include <vector>

#include "combat/shell_system.hpp"
#include "ecs/component_manager.hpp"
#include "ecs/components/combat_orders.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/weapon.hpp"
#include "simulation/number_types.hpp"

namespace rts {

class SpatialGrid;
namespace fog { struct SightView; }
namespace presentation { struct CombatEventWorld; }

// What one combat pass is given besides the units. In a match, `sight` is given while sides have
// to see what they shoot at (after begin_match), and `report` is where shots and hits are told to
// the view. Neither is kept.
struct CombatPass {
    const fog::SightView* sight = nullptr;
    const presentation::CombatEventWorld* report = nullptr;
};

namespace combat {

struct InterceptSolution {
    Fixed aim_x;
    Fixed aim_y;
    Fixed time_to_impact;   // seconds
    bool valid;
};

InterceptSolution calculate_intercept(Fixed shooter_x, Fixed shooter_y, Fixed projectile_speed,
                                      Fixed target_x, Fixed target_y, Fixed target_vel_x, Fixed target_vel_y);

// Live targets for one fire pass, laid out by cell so a volley does not pay a spatial-grid query
// plus component lookups for every nearby unit. SCRATCH, not match state: every pass that fires
// rebuilds all of it from the components before reading it. It is kept between passes only so
// that its vectors keep their room.
struct TargetIndex {
    struct Candidate {
        EntityId id;
        Fixed x, y;
        FactionId faction;
        bool in_air = false;
        Fixed altitude;
    };
    std::vector<Candidate> candidates;
    std::vector<Candidate> sort_buffer;
    std::vector<std::uint32_t> cell_starts;
    std::vector<std::uint32_t> cell_cursor;
    Fixed min_x, min_y, cell_size = Fixed::one();
    int columns = 0, rows = 0;
};

// Indexes the living, sided units among `entities`.
void build_target_index(TargetIndex& index, const std::vector<EntityId>& entities, ComponentManager& component_manager);

// The unit to shoot at: the ordered one if it can be, else the nearest in the index. With
// `sight_rule` given, nothing the side cannot see is a target.
FireSolution find_target(
    const TargetIndex& index,
    Fixed shooter_x, Fixed shooter_y, Fixed view_range, FactionId faction,
    ComponentManager& component_manager,
    EntityId explicit_target = 0,
    bool hits_ground = true,
    bool hits_air = false,
    Fixed max_target_altitude = default_weapon_ceiling(),
    const fog::SightView* sight_rule = nullptr);

FireSolution calculate_fire_solution(Fixed shooter_x, Fixed shooter_y, Fixed target_x, Fixed target_y,
                                     Fixed target_vel_x, Fixed target_vel_y, const Weapon& weapon);

// Counts down every weapon's cooldown and fires those that are ready. Writes cooldowns and new
// shells; `spatial` is only asked.
void resolve_fire(SpatialGrid& spatial, ComponentManager& component_manager, ProjectileState& shells,
                  TargetIndex& scratch, const CombatPass& pass = {});

// An order to attack one unit: nothing for a unit without a side or against its own.
void start_attack(ComponentManager& component_manager, EntityId shooter_id, EntityId target_id);
// Takes away the unit's shot and its order to attack.
void release_fire_orders(ComponentManager& component_manager, EntityId entity);

}  // namespace combat
}  // namespace rts
