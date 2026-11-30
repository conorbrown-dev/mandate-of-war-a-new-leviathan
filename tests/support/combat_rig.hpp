#pragma once
// A TEST FIXTURE: combat's functions with the state they take kept beside them, so a test can run
// a piece of combat by itself. It decides nothing; each member passes its state to the rule of the
// same name (combat/fire_pass.hpp, combat/shell_system.hpp). One made by itself holds its own
// shells; one made for a match works on the match's.

#include <cstddef>
#include <memory>
#include <utility>

#include "combat/fire_pass.hpp"
#include "combat/shell_system.hpp"

namespace rts {

using combat::InterceptSolution;

struct InterceptRig {
    template <class... Arguments>
    InterceptSolution calculate_intercept(Arguments&&... arguments) const {
        return combat::calculate_intercept(std::forward<Arguments>(arguments)...);
    }
};

class ShellRig {
public:
    explicit ShellRig(std::size_t max_projectiles = 1000)
        : own_(std::make_unique<ProjectileState>()), state_(own_.get()) {
        state_->max_projectiles = max_projectiles;
    }
    explicit ShellRig(ProjectileState& state) : state_(&state) {}

    void spawn(Fixed x, Fixed y, Fixed vel_x, Fixed vel_y, Fixed speed, Amount damage, Fixed aoe_radius,
               std::uint32_t lifetime_ticks, FactionId faction_id, bool hits_ground = true, bool hits_air = false,
               Fixed max_target_altitude = default_weapon_ceiling()) {
        combat::spawn_shell(*state_, x, y, vel_x, vel_y, speed, damage, aoe_radius, lifetime_ticks, faction_id,
                            hits_ground, hits_air, max_target_altitude);
    }
    void update(SpatialGrid& spatial, ComponentManager& components,
                const presentation::CombatEventWorld* report = nullptr) {
        combat::shell_system(*state_, spatial, components, report);
    }
    void clear() { combat::clear_shells(*state_); }
    const std::vector<Projectile>& projectiles() const { return state_->projectiles; }
    ProjectileState& state() const { return *state_; }
    std::size_t active_count() const { return combat::active_shell_count(*state_); }
    std::size_t total_spawned() const { return state_->total_spawned; }

private:
    std::unique_ptr<ProjectileState> own_;
    ProjectileState* state_;
};

class CombatRig {
public:
    CombatRig() : own_targets_(std::make_unique<combat::TargetIndex>()), targets_(own_targets_.get()) {}
    CombatRig(ProjectileState& shells, combat::TargetIndex& targets) : shells_(shells), targets_(&targets) {}

    void update(SpatialGrid& spatial, ComponentManager& components, const CombatPass& pass = {}) {
        resolve_fire(spatial, components, pass);
        shells_.update(spatial, components, pass.report);
    }
    void resolve_fire(SpatialGrid& spatial, ComponentManager& components, const CombatPass& pass = {}) {
        combat::resolve_fire(spatial, components, shells_.state(), *targets_, pass);
    }
    template <class... Arguments>
    FireSolution find_target(Arguments&&... arguments) {
        return combat::find_target(*targets_, std::forward<Arguments>(arguments)...);
    }
    FireSolution calculate_fire_solution(Fixed shooter_x, Fixed shooter_y, Fixed target_x, Fixed target_y,
                                         Fixed target_vel_x, Fixed target_vel_y, const Weapon& weapon) {
        return combat::calculate_fire_solution(shooter_x, shooter_y, target_x, target_y, target_vel_x,
                                               target_vel_y, weapon);
    }
    void start_attack(EntityId shooter, EntityId target, ComponentManager& components) {
        combat::start_attack(components, shooter, target);
    }
    void unregister_entity(EntityId entity, ComponentManager& components) {
        combat::release_fire_orders(components, entity);
    }
    ShellRig& projectile_manager() & { return shells_; }
    // Of a rig made for one expression: a view of its own, so that no reference outlives the rig
    // (binding `auto&` to it does not compile). Only a match's rig is made that way.
    ShellRig projectile_manager() && { return ShellRig(shells_.state()); }

private:
    ShellRig shells_;
    std::unique_ptr<combat::TargetIndex> own_targets_;
    combat::TargetIndex* targets_;
};

}  // namespace rts
