#include "simulation/coord.hpp"
#include "combat/air_domain.hpp"
#include "combat/combat_manager.hpp"
#include <algorithm>
#include <limits>

#include "spatial/spatial_grid.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/weapon.hpp"
#include "combat/engagement_altitude.hpp"
#include "combat/legacy_timing.hpp"
#include "mow/sim/ticks.hpp"
#include "simulation/motion_math.hpp"

namespace rts {

InterceptSolution InterceptCalculator::calculate_intercept(
    Coord shooter_x, Coord shooter_y, Coord projectile_speed,
    Coord target_x, Coord target_y, Coord target_vel_x, Coord target_vel_y
) {
    InterceptSolution solution{};
    solution.valid = false;
    for (const Coord value : {shooter_x, shooter_y, projectile_speed, target_x, target_y, target_vel_x, target_vel_y}) {
        if (!is_finite(value)) return solution;
    }

    const Fixed zero = Fixed::zero(), two = Fixed::from_int(2);
    const Fixed dx = to_fixed(target_x) - to_fixed(shooter_x);
    const Fixed dy = to_fixed(target_y) - to_fixed(shooter_y);
    const Fixed vx = to_fixed(target_vel_x), vy = to_fixed(target_vel_y);
    const Fixed speed = to_fixed(projectile_speed);

    // The shell meets the target when |d + v t| = s t: a t^2 + b t + c = 0.
    const Fixed a = vx * vx + vy * vy - speed * speed;
    const Fixed b = two * (vx * dx + vy * dy);
    const Fixed c = dx * dx + dy * dy;
    const auto meet = [&](Fixed t) {
        solution.time_to_impact = to_coord(t);
        solution.aim_x = to_coord(to_fixed(target_x) + vx * t);
        solution.aim_y = to_coord(to_fixed(target_y) + vy * t);
        solution.valid = true;
    };

    // When the target is as fast as the shell (their squared speeds within 1 m^2/s^2, about
    // 0.003 m/s at artillery speeds) the t^2 term vanishes and the equation is a straight line.
    // Dividing by so small an `a` would also overflow the squared term below.
    if (mow::sim::abs(a) < Fixed::one()) {
        if (b == zero) {
            if (c == zero) {
                meet(zero);
                solution.aim_x = shooter_x;
                solution.aim_y = shooter_y;
            }
            return solution;
        }
        const Fixed t = -c / b;
        if (t > zero) meet(t);
        return solution;
    }

    // Written as t^2 + 2 p t + q = 0 so that no intermediate is larger than the answer needs:
    // b^2 - 4ac itself would overflow Fixed for a distant, fast target.
    const Fixed p = b / (two * a);
    const Fixed q = c / a;
    const Fixed discriminant = p * p - q;
    if (discriminant < zero) return solution;
    const Fixed root = mow::sim::sqrt(discriminant);
    const Fixed early = -p - root, late = -p + root;
    const Fixed t = early < zero ? late : early;
    if (t < zero) return solution;
    meet(t);
    return solution;
}

CombatManager::CombatManager() {}

void CombatManager::update(Coord delta_ms, SpatialGrid& spatial_grid, ComponentManager& component_manager) {
    resolve_fire(delta_ms, spatial_grid, component_manager);
    projectile_manager_.update(delta_ms, spatial_grid, component_manager);
}

void CombatManager::register_entity(EntityId entity) {
}

void CombatManager::unregister_entity(EntityId entity) {
    state_.pending_fire.erase(entity);
    state_.explicit_attack_targets.erase(entity);
}

void CombatManager::start_attack(EntityId shooter_id, EntityId target_id, ComponentManager& component_manager) {
    auto* shooter_faction = component_manager.get_component<Faction>(shooter_id);
    auto* target_faction = component_manager.get_component<Faction>(target_id);
    
    if (!shooter_faction || !target_faction || shooter_faction->faction_id == target_faction->faction_id) {
        return;
    }
    
    state_.pending_fire[shooter_id].target_id = target_id;
    state_.pending_fire[shooter_id].valid = true;
    state_.explicit_attack_targets.insert(shooter_id);
}

void CombatManager::reset() {
    sight_check_ = nullptr;
    projectile_manager_.clear();
    state_.damaged_entities.clear();
    state_.pending_fire.clear();
    state_.explicit_attack_targets.clear();
}

FireSolution CombatManager::find_target(
    Coord shooter_x, Coord shooter_y, Coord view_range, FactionId faction,
    ComponentManager& component_manager,
    EntityId explicit_target,
    bool hits_ground,
    bool hits_air,
    Coord max_target_altitude
) {
    FireSolution solution{};
    solution.valid = false;
    
    const Fixed sight = to_fixed(view_range);
    const Fixed from_x = to_fixed(shooter_x), from_y = to_fixed(shooter_y);

    if (explicit_target > 0) {
        auto* target_pos = component_manager.get_component<Position>(explicit_target);
        auto* target_faction = component_manager.get_component<Faction>(explicit_target);
        auto* target_health = component_manager.get_component<Health>(explicit_target);

        if (target_pos && target_faction && target_health && !target_health->is_dead &&
            target_faction->faction_id != faction &&
            weapon_reaches(hits_ground, hits_air, is_air_target(component_manager, explicit_target)) &&
            engagement_altitude(explicit_target, component_manager) <= max_target_altitude) {
            const Fixed dx = to_fixed(target_pos->x) - from_x;
            const Fixed dy = to_fixed(target_pos->y) - from_y;

            if (motion::within(dx, dy, sight) && (!sight_check_ || sight_check_(faction, explicit_target))) {
                solution.target_id = explicit_target;
                solution.aim_x = target_pos->x;
                solution.aim_y = target_pos->y;
                solution.projectile_speed = 0;
                solution.damage = 0;
                solution.aoe_radius = 0;
                solution.lead_bias = to_coord(motion::length(dx, dy));
                solution.valid = true;
                return solution;
            }
        }
    }

    if (target_candidates_.empty()) return solution;
    const auto cell_index = [this](Fixed offset, int count) {
        return static_cast<int>(std::clamp<int64_t>(floor_cells(offset), 0, count - 1));
    };
    const int first_column = cell_index(from_x - sight - target_min_x_, target_columns_);
    const int last_column = cell_index(from_x + sight - target_min_x_, target_columns_);
    const int first_row = cell_index(from_y - sight - target_min_y_, target_rows_);
    const int last_row = cell_index(from_y + sight - target_min_y_, target_rows_);

    // The nearest so far, as the offset to it: distances are compared exactly, with no square root.
    Fixed best_x, best_y;
    uint64_t best_squared = std::numeric_limits<uint64_t>::max();
    for (int row = first_row; row <= last_row; ++row) {
        const size_t row_offset = static_cast<size_t>(row) * static_cast<size_t>(target_columns_);
        const uint32_t begin = target_cell_starts_[row_offset + first_column];
        const uint32_t end = target_cell_starts_[row_offset + last_column + 1];
        for (uint32_t index = begin; index < end; ++index) {
            const auto& candidate = target_candidates_[index];
            if (candidate.faction == faction || !weapon_reaches(hits_ground, hits_air, candidate.in_air) ||
                candidate.altitude > max_target_altitude) continue;
            const Fixed dx = candidate.x - from_x;
            const Fixed dy = candidate.y - from_y;
            if (!motion::within(dx, dy, sight)) continue;
            // Within sight, so both offsets are at most a few kilometres: the squares fit.
            const uint64_t ax = motion::magnitude_of(dx), ay = motion::magnitude_of(dy);
            const uint64_t squared = ax * ax + ay * ay;
            if ((!solution.valid || squared < best_squared ||
                 (squared == best_squared && candidate.id < solution.target_id)) &&
                (!sight_check_ || sight_check_(faction, candidate.id))) {
                solution.target_id = candidate.id;
                solution.aim_x = candidate.at_x;
                solution.aim_y = candidate.at_y;
                solution.projectile_speed = 0;
                solution.damage = 0;
                solution.aoe_radius = 0;
                solution.valid = true;
                best_squared = squared;
                best_x = dx;
                best_y = dy;
            }
        }
    }
    if (solution.valid) solution.lead_bias = to_coord(motion::length(best_x, best_y));

    return solution;
}

int64_t CombatManager::floor_cells(Fixed offset) const {
    const int64_t size = target_cell_size_.raw();
    int64_t cells = offset.raw() / size;
    if (offset.raw() % size != 0 && offset.raw() < 0) --cells;
    return cells;
}

void CombatManager::build_target_index(const std::vector<EntityId>& entities, ComponentManager& component_manager) {
    target_candidates_.clear();
    Fixed min_x = Fixed::max(), min_y = Fixed::max();
    Fixed max_x = Fixed::min(), max_y = Fixed::min();
    for (const auto entity_id : entities) {
        if (entity_id == 0) continue;
        const auto* position = component_manager.get_component<Position>(entity_id);
        const auto* faction = component_manager.get_component<Faction>(entity_id);
        const auto* health = component_manager.get_component<Health>(entity_id);
        if (!position || !faction || !health || health->is_dead ||
            !is_finite(position->x) || !is_finite(position->y)) continue;
        const Fixed x = to_fixed(position->x), y = to_fixed(position->y);
        target_candidates_.push_back({entity_id, x, y, position->x, position->y, faction->faction_id,
                                      is_air_target(component_manager, entity_id),
                                      engagement_altitude(entity_id, component_manager)});
        min_x = mow::sim::min(min_x, x);
        max_x = mow::sim::max(max_x, x);
        min_y = mow::sim::min(min_y, y);
        max_y = mow::sim::max(max_y, y);
    }
    if (target_candidates_.empty()) return;

    // Cell size grows with the battlefield so the table stays bounded.
    constexpr Fixed MIN_CELL_SIZE = Fixed::from_int(32);
    const Fixed cells_per_axis = Fixed::from_int(256);
    target_cell_size_ = mow::sim::max(MIN_CELL_SIZE, mow::sim::max((max_x - min_x) / cells_per_axis, (max_y - min_y) / cells_per_axis));
    target_min_x_ = min_x;
    target_min_y_ = min_y;
    target_columns_ = static_cast<int>(floor_cells(max_x - min_x)) + 1;
    target_rows_ = static_cast<int>(floor_cells(max_y - min_y)) + 1;

    // Counting sort into row-major cells, so a span of columns in one row is
    // a single contiguous range.
    const auto cell_of = [this](const TargetCandidate& candidate) {
        const auto column = static_cast<size_t>(floor_cells(candidate.x - target_min_x_));
        const auto row = static_cast<size_t>(floor_cells(candidate.y - target_min_y_));
        return row * static_cast<size_t>(target_columns_) + column;
    };
    target_cell_starts_.assign(static_cast<size_t>(target_columns_) * target_rows_ + 1, 0);
    for (const auto& candidate : target_candidates_) ++target_cell_starts_[cell_of(candidate) + 1];
    for (size_t cell = 1; cell < target_cell_starts_.size(); ++cell) target_cell_starts_[cell] += target_cell_starts_[cell - 1];
    target_cell_cursor_.assign(target_cell_starts_.begin(), target_cell_starts_.end() - 1);
    target_sort_buffer_.resize(target_candidates_.size());
    for (const auto& candidate : target_candidates_) target_sort_buffer_[target_cell_cursor_[cell_of(candidate)]++] = candidate;
    target_candidates_.swap(target_sort_buffer_);
}

FireSolution CombatManager::calculate_fire_solution(
    Coord shooter_x, Coord shooter_y, Coord target_x, Coord target_y,
    Coord target_vel_x, Coord target_vel_y, const Weapon& weapon
) {
    FireSolution solution{};
    solution.valid = false;
    
    InterceptSolution intercept = intercept_calculator_.calculate_intercept(
        shooter_x, shooter_y, weapon.projectile_speed,
        target_x, target_y, target_vel_x, target_vel_y
    );
    
    if (intercept.valid) {
        solution.aim_x = intercept.aim_x;
        solution.aim_y = intercept.aim_y;
        solution.projectile_speed = weapon.projectile_speed;
        solution.damage = weapon.damage;
        solution.aoe_radius = weapon.aoe_radius;
        solution.lead_bias = weapon.lead_bias;
        solution.valid = true;
    }
    
    return solution;
}

void CombatManager::resolve_fire(
    Coord delta_ms, SpatialGrid& spatial_grid, ComponentManager& component_manager
) {
    auto entities = spatial_grid.query_all();
    const uint32_t ticks_passed = delta_ms > 0 ? static_cast<uint32_t>(delta_ms) / mow::sim::kTickMilliseconds : 0;
    
    bool have_live_faction = false;
    bool have_opposing_factions = false;
    FactionId first_live_faction = FactionId::ELITE_PRECISION;

    // Advance cooldowns in O(n), but avoid an expensive target query for every
    // unit when the world contains no opposing live factions. This keeps the
    // Goal 02 single-faction scale workload isolated from provisional combat.
    for (auto entity_id : entities) {
        if (entity_id == 0) continue;

        auto* pos = component_manager.get_component<Position>(entity_id);
        auto* faction = component_manager.get_component<Faction>(entity_id);
        auto* health = component_manager.get_component<Health>(entity_id);
        
        if (!pos || !faction || !health || health->is_dead) {
            continue;
        }

        if (!have_live_faction) {
            first_live_faction = faction->faction_id;
            have_live_faction = true;
        } else if (faction->faction_id != first_live_faction) {
            have_opposing_factions = true;
        }

        auto* weapon = component_manager.get_component<Weapon>(entity_id);
        if (weapon) weapon->cooldown_ticks -= std::min(weapon->cooldown_ticks, ticks_passed);
    }

    if (!have_opposing_factions) {
        return;
    }

    build_target_index(entities, component_manager);
    
    for (auto entity_id : entities) {
        if (entity_id == 0) continue;
        
        auto* pos = component_manager.get_component<Position>(entity_id);
        auto* faction = component_manager.get_component<Faction>(entity_id);
        auto* health = component_manager.get_component<Health>(entity_id);
        
        if (!pos || !faction || !health || health->is_dead) {
            continue;
        }
        
        auto* weapon = component_manager.get_component<Weapon>(entity_id);
        // An unarmed unit, such as a cargo aircraft, has nothing to fire.
        if (!weapon || weapon->damage <= 0 || (!weapon->hits_ground && !weapon->hits_air)) {
            continue;
        }
        
        const auto* aircraft=component_manager.get_component<Aircraft>(entity_id);
        if(aircraft && aircraft->status!=Aircraft::Status::AIRBORNE) continue;
        if (weapon->cooldown_ticks == 0) {
            FireSolution target = find_target(
                pos->x, pos->y, component_manager.get_component<UnitData>(entity_id)
                    ? std::min(weapon->range, component_manager.get_component<UnitData>(entity_id)->view_range)
                    : weapon->range, faction->faction_id,
                component_manager,
                state_.explicit_attack_targets.count(entity_id) > 0 ? state_.pending_fire.at(entity_id).target_id : 0,
                weapon->hits_ground, weapon->hits_air, weapon->max_target_altitude
            );
            
            if (target.valid) {
                // Ground targets are fired on where they stand, as balanced.
                // An aircraft in flight is too fast for that, so fire control
                // leads it: the shot goes where it will be.
                Coord lead_x = 0;
                Coord lead_y = 0;
                const auto* target_aircraft = component_manager.get_component<Aircraft>(target.target_id);
                // A VTOL flying home has a velocity too. Other returning aircraft are moved
                // without one, so they are fired on where they stand.
                if (target_aircraft && (target_aircraft->status == Aircraft::Status::AIRBORNE ||
                                        target_aircraft->status == Aircraft::Status::RETURNING)) {
                    if (const auto* target_velocity = component_manager.get_component<Velocity>(target.target_id)) {
                        lead_x = target_velocity->x;
                        lead_y = target_velocity->y;
                    }
                }
                FireSolution fire = calculate_fire_solution(
                    pos->x, pos->y,
                    target.aim_x, target.aim_y,
                    lead_x, lead_y, *weapon
                );
                
                if (fire.valid) {
                    const Fixed dx = to_fixed(fire.aim_x) - to_fixed(pos->x);
                    const Fixed dy = to_fixed(fire.aim_y) - to_fixed(pos->y);
                    const Fixed mag = motion::length(dx, dy);
                    const Fixed muzzle = to_fixed(fire.projectile_speed);
                    // Multiplied before dividing, which keeps the direction to the last bit.
                    const Coord vel_x = mag > Fixed::zero() ? to_coord(dx * muzzle / mag) : fire.projectile_speed;
                    const Coord vel_y = mag > Fixed::zero() ? to_coord(dy * muzzle / mag) : 0;
                    
                    // An infantry formation fires with the soldiers it has left.
                    decltype(health->current) strength = 1;
                    if (const auto* unit_data = component_manager.get_component<UnitData>(entity_id)) {
                        const auto& prototypes = get_unit_prototypes();
                        const auto found = prototypes.find(static_cast<UnitType>(unit_data->unit_type));
                        if (found != prototypes.end())
                            strength = formation_strength_fraction(found->second.soldiers, health->current, health->max);
                    }
                    fire.damage *= strength;

                    const auto spawned_before = projectile_manager_.total_spawned();
                    projectile_manager_.spawn(
                        pos->x, pos->y, vel_x, vel_y, fire.projectile_speed,
                        fire.damage, fire.aoe_radius, 3, faction->faction_id,
                        weapon->hits_ground, weapon->hits_air, weapon->max_target_altitude
                    );
                    
                    if (event_sink_ && projectile_manager_.total_spawned() != spawned_before)
                        event_sink_(CombatEventKind::SHOT, entity_id, vel_x, vel_y);
                    weapon->cooldown_ticks = combat::reload_ticks(weapon->fire_rate);
                }
            }
        }
    }
}

} // namespace rts
