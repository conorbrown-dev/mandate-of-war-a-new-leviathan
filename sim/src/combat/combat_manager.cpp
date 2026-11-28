#include "combat/air_domain.hpp"
#include "combat/combat_manager.hpp"
#include "simulation/presentation_events.hpp"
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
    Fixed shooter_x, Fixed shooter_y, Fixed speed,
    Fixed target_x, Fixed target_y, Fixed vx, Fixed vy
) {
    InterceptSolution solution{};
    solution.valid = false;

    const Fixed zero = Fixed::zero(), two = Fixed::from_int(2);
    const Fixed dx = target_x - shooter_x;
    const Fixed dy = target_y - shooter_y;

    // The shell meets the target when |d + v t| = s t: a t^2 + b t + c = 0.
    const Fixed a = vx * vx + vy * vy - speed * speed;
    const Fixed b = two * (vx * dx + vy * dy);
    const Fixed c = dx * dx + dy * dy;
    const auto meet = [&](Fixed t) {
        solution.time_to_impact = t;
        solution.aim_x = combat::held_single(target_x + vx * t);
        solution.aim_y = combat::held_single(target_y + vy * t);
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

CombatManager::CombatManager() : own_(std::make_unique<std::vector<EntityId>>()), damaged_entities_(*own_) {}

void CombatManager::update(SpatialGrid& spatial_grid, ComponentManager& component_manager, const CombatPass& pass) {
    resolve_fire(spatial_grid, component_manager, pass);
    projectile_manager_.update(spatial_grid, component_manager, pass.report);
}

void CombatManager::register_entity(EntityId /*entity*/) {
}

void CombatManager::unregister_entity(EntityId entity, ComponentManager& component_manager) {
    component_manager.remove_component<PendingFire>(entity);
    component_manager.remove_component<AttackOrder>(entity);
}

void CombatManager::start_attack(EntityId shooter_id, EntityId target_id, ComponentManager& component_manager) {
    auto* shooter_faction = component_manager.get_component<Faction>(shooter_id);
    auto* target_faction = component_manager.get_component<Faction>(target_id);
    
    if (!shooter_faction || !target_faction || shooter_faction->faction_id == target_faction->faction_id) {
        return;
    }
    
    // A shot already lined up keeps its other figures; only whom it is for changes.
    PendingFire pending;
    if (const auto* held = component_manager.get_component<PendingFire>(shooter_id)) pending = *held;
    pending.shot.target_id = target_id;
    pending.shot.valid = true;
    component_manager.add_component(shooter_id, pending);
    component_manager.add_component(shooter_id, AttackOrder{});
}

FireSolution CombatManager::find_target(
    Fixed from_x, Fixed from_y, Fixed sight, FactionId faction,
    ComponentManager& component_manager,
    EntityId explicit_target,
    bool hits_ground,
    bool hits_air,
    Fixed max_target_altitude,
    const fog::SightView* sight_rule
) {
    FireSolution solution{};
    solution.valid = false;

    if (explicit_target > 0) {
        auto* target_pos = component_manager.get_component<Position>(explicit_target);
        auto* target_faction = component_manager.get_component<Faction>(explicit_target);
        auto* target_health = component_manager.get_component<Health>(explicit_target);

        if (target_pos && target_faction && target_health && !target_health->is_dead &&
            target_faction->faction_id != faction &&
            weapon_reaches(hits_ground, hits_air, is_air_target(component_manager, explicit_target)) &&
            engagement_altitude(explicit_target, component_manager) <= max_target_altitude) {
            const Fixed dx = target_pos->x - from_x;
            const Fixed dy = target_pos->y - from_y;

            if (motion::within(dx, dy, sight) && (!sight_rule || fog::is_visible_to(*sight_rule, faction, explicit_target))) {
                solution.target_id = explicit_target;
                solution.aim_x = target_pos->x;
                solution.aim_y = target_pos->y;
                solution.projectile_speed = Fixed::zero();
                solution.damage = Amount::zero();
                solution.aoe_radius = Fixed::zero();
                solution.lead_bias = motion::length(dx, dy);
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
        const uint32_t begin = target_cell_starts_[row_offset + static_cast<size_t>(first_column)];
        const uint32_t end = target_cell_starts_[row_offset + static_cast<size_t>(last_column + 1)];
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
                (!sight_rule || fog::is_visible_to(*sight_rule, faction, candidate.id))) {
                solution.target_id = candidate.id;
                solution.aim_x = candidate.x;
                solution.aim_y = candidate.y;
                solution.projectile_speed = Fixed::zero();
                solution.damage = Amount::zero();
                solution.aoe_radius = Fixed::zero();
                solution.valid = true;
                best_squared = squared;
                best_x = dx;
                best_y = dy;
            }
        }
    }
    if (solution.valid) solution.lead_bias = motion::length(best_x, best_y);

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
        if (!position || !faction || !health || health->is_dead) continue;
        const Fixed x = position->x, y = position->y;
        target_candidates_.push_back({entity_id, x, y, faction->faction_id,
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
    target_cell_starts_.assign(static_cast<size_t>(target_columns_) * static_cast<size_t>(target_rows_) + 1, 0);
    for (const auto& candidate : target_candidates_) ++target_cell_starts_[cell_of(candidate) + 1];
    for (size_t cell = 1; cell < target_cell_starts_.size(); ++cell) target_cell_starts_[cell] += target_cell_starts_[cell - 1];
    target_cell_cursor_.assign(target_cell_starts_.begin(), target_cell_starts_.end() - 1);
    target_sort_buffer_.resize(target_candidates_.size());
    for (const auto& candidate : target_candidates_) target_sort_buffer_[target_cell_cursor_[cell_of(candidate)]++] = candidate;
    target_candidates_.swap(target_sort_buffer_);
}

FireSolution CombatManager::calculate_fire_solution(
    Fixed shooter_x, Fixed shooter_y, Fixed target_x, Fixed target_y,
    Fixed target_vel_x, Fixed target_vel_y, const Weapon& weapon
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
    SpatialGrid& spatial_grid, ComponentManager& component_manager, const CombatPass& pass
) {
    auto entities = spatial_grid.query_all();
    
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
        if (weapon && weapon->cooldown_ticks > 0) --weapon->cooldown_ticks;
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
        if (!weapon || weapon->damage <= Amount::zero() || (!weapon->hits_ground && !weapon->hits_air)) {
            continue;
        }
        
        const auto* aircraft=component_manager.get_component<Aircraft>(entity_id);
        if(aircraft && aircraft->status!=Aircraft::Status::AIRBORNE) continue;
        if (weapon->cooldown_ticks == 0) {
            const Fixed at_x = pos->x, at_y = pos->y;
            const auto* own_data = component_manager.get_component<UnitData>(entity_id);
            // An order to attack one target is kept with the shot it is for, and a match never has the
            // one without the other. A hand-made save can, so the shot is looked for, not taken as there.
            const PendingFire* ordered = component_manager.get_component<AttackOrder>(entity_id)
                                             ? component_manager.get_component<PendingFire>(entity_id)
                                             : nullptr;
            FireSolution target = find_target(
                at_x, at_y,
                own_data ? mow::sim::min(weapon->range, own_data->view_range) : weapon->range,
                faction->faction_id,
                component_manager,
                ordered ? ordered->shot.target_id : 0,
                weapon->hits_ground, weapon->hits_air, weapon->max_target_altitude,
                pass.sight
            );
            
            if (target.valid) {
                // Ground targets are fired on where they stand, as balanced.
                // An aircraft in flight is too fast for that, so fire control
                // leads it: the shot goes where it will be.
                Fixed lead_x, lead_y;
                const auto* target_aircraft = component_manager.get_component<Aircraft>(target.target_id);
                if (target_aircraft && target_aircraft->status == Aircraft::Status::AIRBORNE) {
                    if (const auto* target_velocity = component_manager.get_component<Velocity>(target.target_id)) {
                        lead_x = target_velocity->x;
                        lead_y = target_velocity->y;
                    }
                }
                FireSolution fire = calculate_fire_solution(
                    at_x, at_y,
                    target.aim_x, target.aim_y,
                    lead_x, lead_y, *weapon
                );

                if (fire.valid) {
                    const Fixed dx = fire.aim_x - at_x;
                    const Fixed dy = fire.aim_y - at_y;
                    const Fixed mag = motion::length(dx, dy);
                    const Fixed muzzle = fire.projectile_speed;
                    // Multiplied before dividing, which keeps the direction to the last bit.
                    const Fixed vel_x = combat::held_single(mag > Fixed::zero() ? dx * muzzle / mag : muzzle);
                    const Fixed vel_y = combat::held_single(mag > Fixed::zero() ? dy * muzzle / mag : Fixed::zero());
                    
                    // An infantry formation fires with the soldiers it has left.
                    Amount strength = Amount::one();
                    if (const auto* unit_data = component_manager.get_component<UnitData>(entity_id)) {
                        const auto& prototypes = get_unit_prototypes();
                        const auto found = prototypes.find(static_cast<UnitType>(unit_data->unit_type));
                        if (found != prototypes.end())
                            strength = formation_strength_fraction(found->second.soldiers, health->current, health->max);
                    }
                    fire.damage = mow::sim::product(fire.damage, strength);

                    const auto spawned_before = projectile_manager_.total_spawned();
                    projectile_manager_.spawn(
                        at_x, at_y, vel_x, vel_y, fire.projectile_speed,
                        fire.damage, fire.aoe_radius, combat::shell_lifetime_ticks(), faction->faction_id,
                        weapon->hits_ground, weapon->hits_air, weapon->max_target_altitude
                    );
                    
                    if (pass.report && projectile_manager_.total_spawned() != spawned_before)
                        presentation::record_combat_event(*pass.report, CombatEventKind::SHOT, entity_id, vel_x, vel_y);
                    weapon->cooldown_ticks = weapon->reload_ticks;
                }
            }
        }
    }
}

} // namespace rts
