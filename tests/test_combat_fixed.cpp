// Combat in fixed-point (S18): the timing the user chose to keep, and targeting, interception and
// shell hits checked against exact (floating-point) answers.

#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "shells.hpp"
#include "combat/combat_manager.hpp"
#include "combat/legacy_timing.hpp"
#include "ecs/component_manager.hpp"
#include "ecs/components/faction.hpp"
#include "mow/sim/rng.hpp"
#include "spatial/spatial_grid.hpp"
#include "test_framework.hpp"
#include "fx.hpp"

using namespace rts;

namespace {

void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

// A time as the unit data writes it, taken the way the data loader takes it.
legacy::Single written(float seconds) { return combat::data_seconds(amount_from_data(static_cast<double>(seconds))); }

// The ticks the floating-point countdown took.
uint32_t old_countdown(float left) {
    uint32_t ticks = 0;
    while (left > 0.0f) {
        left = std::max(0.0f, left - 50.0f / 1000.0f);
        ++ticks;
    }
    return ticks;
}

struct Field {
    ComponentManager components;
    SpatialGrid grid{Fixed::from_int(100)};
    CombatManager combat;

    void unit(EntityId id, float x, float y, FactionId side, float hp = 100.0f) {
        components.add_component(id, Position{fx(x), fx(y), fx(0.0f)});
        components.add_component(id, Faction{side});
        components.add_component(id, Health{rts::to_amount(hp), rts::to_amount(hp)});
        grid.insert(id, fx(x), fx(y));
    }
    void arm(EntityId id, float range, float reload_seconds, float damage = 1.0f, float speed = 200.0f) {
        Weapon weapon{to_amount(damage), to_fixed(range), combat::reload_ticks(written(reload_seconds)), to_fixed(speed),
                      Fixed::from_ratio(1, 2), Fixed::one(), 0};
        components.add_component(id, weapon);
    }
};

}  // namespace

TEST(reloads_and_shell_flights_last_as_long_as_the_float_countdown_made_them) {
    // The reload times in the unit data, and the ticks the old combat actually took. Seven of
    // them are one tick longer than the data says: kept on purpose (combat/legacy_timing.hpp).
    const std::pair<float, uint32_t> played[] = {
        {0.1f, 2},  {0.25f, 6},  {0.5f, 10}, {0.8f, 16}, {1.0f, 20},  {1.2f, 25},  {1.3f, 27},
        {1.5f, 31}, {1.8f, 37},  {2.0f, 41}, {2.2f, 45}, {5.0f, 100}, {6.0f, 120}};
    for (const auto& [seconds, ticks] : played) {
        check(combat::reload_ticks(written(seconds)) == ticks, ("reload of " + std::to_string(seconds) + " s").c_str());
    }
    check(combat::kShellLifetimeTicks == 61 && flight_ticks(3.0f) == combat::kShellLifetimeTicks,
          "a 3 s shell expires on its 61st tick");
    // Any value the data can write counts exactly as the old loop did, and so does any unit's
    // first-shot delay from it.
    mow::sim::Pcg32 rng(18, 1);
    for (int i = 0; i < 5000; ++i) {
        const uint32_t millionths = rng.bounded(8000001);
        const float seconds = static_cast<float>(millionths) / 1000000.0f;
        const legacy::Single taken = combat::data_seconds(Amount::from_raw(millionths));
        check(combat::reload_ticks(taken) == old_countdown(seconds), "the same count as the old countdown");
        const uint32_t id = rng.bounded(100000);
        const float delay = seconds * (0.25f + 0.75f * static_cast<float>(id % 97u) / 96.0f);
        check(combat::first_shot_ticks(taken, id) == old_countdown(delay), "the same first-shot delay as the old code's");
    }
    check(combat::reload_ticks(written(0.0f)) == 0 && combat::reload_ticks(written(-1.0f)) == 0 &&
              combat::reload_ticks(written(std::numeric_limits<float>::quiet_NaN())) == 0,
          "nothing, negative or not a number is ready at once");
    check(combat::reload_ticks(written(std::numeric_limits<float>::infinity())) == combat::kMostTimerTicks,
          "nonsense cannot loop for ever");
}

TEST(a_weapon_fires_on_the_same_ticks_it_always_did) {
    Field field;
    field.unit(1, 0.0f, 0.0f, FactionId::ELITE_PRECISION);
    field.unit(2, 60.0f, 0.0f, FactionId::MASS_WARFARE, 1.0e9f);
    field.arm(1, 100.0f, 2.2f);
    std::vector<int> shots;
    size_t before = 0;
    for (int tick = 1; tick <= 140; ++tick) {
        field.combat.update(field.grid, field.components);
        const size_t now = field.combat.projectile_manager().total_spawned();
        if (now != before) shots.push_back(tick);
        before = now;
    }
    check(shots == std::vector<int>({1, 46, 91, 136}), "a 2.2 s weapon fires every 45 ticks, as before");
}

TEST(a_shell_flies_sixty_ticks_of_ten_metres_and_expires_on_the_next) {
    ComponentManager components;
    SpatialGrid grid{Fixed::from_int(100)};
    ProjectileManager shells;
    fire_shell(shells, 0.0f, 0.0f, 200.0f, 0.0f, 200.0f, to_amount(1.0f), 0.0f, 3.0f, FactionId::ELITE_PRECISION, true, false, 15000.0f);
    for (int tick = 1; tick <= 60; ++tick) {
        shells.update(grid, components);
        check(shells.active_count() == 1, "still flying");
    }
    check(shells.projectiles()[0].x == Fixed::from_int(600), "200 m/s for 60 ticks is exactly 600 m");
    shells.update(grid, components);
    check(shells.active_count() == 0, "gone on the 61st");
}

TEST(a_shell_hits_what_its_path_passes_within_reach_of_and_nothing_else) {
    // The shell covers x = 0 to 10 in one tick, with a 1 m blast: a hull 5 m along is hit if its
    // offset from the line is at most 1 m.
    for (const float offset : {0.0f, 0.5f, 0.999f, 1.0f, -0.999f, 1.002f, -1.002f, 3.0f}) {
        Field field;
        field.unit(7, 5.0f, offset, FactionId::MASS_WARFARE, 50.0f);
        fire_shell(field.combat.projectile_manager(), 0.0f, 0.0f, 200.0f, 0.0f, 200.0f, to_amount(10.0f), 1.0f, 3.0f,
                                                FactionId::ELITE_PRECISION, true, false, 15000.0f);
        field.combat.projectile_manager().update(field.grid, field.components);
        const float left = to_coord(field.components.get_component<Health>(7)->current);
        check(left == (std::abs(offset) <= 1.0f ? 40.0f : 50.0f), ("offset " + std::to_string(offset)).c_str());
    }
}

TEST(fire_control_picks_the_nearest_enemy_it_may_shoot_with_ties_to_the_lower_id) {
    mow::sim::Pcg32 rng(18, 2);
    for (int world = 0; world < 300; ++world) {
        Field field;
        field.unit(1, 0.0f, 0.0f, FactionId::ELITE_PRECISION);
        field.arm(1, 500.0f, 1.0f);
        const int enemies = 1 + static_cast<int>(rng.bounded(30));
        EntityId expected = 0;
        long long best = std::numeric_limits<long long>::max();
        for (int i = 0; i < enemies; ++i) {
            // Quarter metres, so every distance is exact; some coincide.
            const int qx = static_cast<int>(rng.bounded(4001)) - 2000, qy = static_cast<int>(rng.bounded(4001)) - 2000;
            const EntityId id = static_cast<EntityId>(10 + i);
            field.unit(id, static_cast<float>(qx) * 0.25f, static_cast<float>(qy) * 0.25f, FactionId::MASS_WARFARE);
            const long long squared = static_cast<long long>(qx) * qx + static_cast<long long>(qy) * qy;
            if (squared <= 2000LL * 2000LL && squared < best) { best = squared; expected = id; }
        }
        field.combat.update(field.grid, field.components);
        const auto& shots = field.combat.projectile_manager().projectiles();
        if (expected == 0) {
            check(shots.empty(), "nothing in range, nothing fired");
            continue;
        }
        check(field.combat.projectile_manager().total_spawned() == 1, "one shot");
        const auto* target = field.components.get_component<Position>(expected);
        if (fl(target->x) == 0.0f && fl(target->y) == 0.0f) continue;
        // The shell may already have hit; when it is still flying, it points at the chosen enemy.
        if (!shots.empty()) {
            const double aim = std::atan2(fl(target->y), fl(target->x)),
                         flying = std::atan2(to_coord(shots[0].vel_y), to_coord(shots[0].vel_x));
            check(std::abs(std::remainder(aim - flying, 6.283185307179586)) < 2e-4, "fired at the nearest");
        } else {
            check(to_coord(field.components.get_component<Health>(expected)->current) < 100.0f ||
                      std::hypot(fl(target->x), fl(target->y)) < 12.0f,
                  "or it has already struck at close range");
        }
    }
}

TEST(a_lead_shot_meets_the_target_where_floating_point_says_it_will) {
    mow::sim::Pcg32 rng(18, 3);
    InterceptCalculator calculator;
    int met = 0, missed = 0;
    for (int i = 0; i < 20000; ++i) {
        const auto quarter = [&rng](int span) { return static_cast<float>(static_cast<int>(rng.bounded(2 * span + 1)) - span) * 0.25f; };
        const float tx = quarter(8000), ty = quarter(8000), vx = quarter(1000), vy = quarter(1000);
        const float speed = 60.0f + quarter(0) + static_cast<float>(rng.bounded(300));
        const InterceptSolution got = calculator.calculate_intercept(Fixed(), Fixed(), to_fixed(speed), to_fixed(tx), to_fixed(ty),
                                                                     to_fixed(vx), to_fixed(vy));
        const double a = static_cast<double>(vx) * vx + static_cast<double>(vy) * vy - static_cast<double>(speed) * speed;
        const double b = 2.0 * (static_cast<double>(vx) * tx + static_cast<double>(vy) * ty);
        const double c = static_cast<double>(tx) * tx + static_cast<double>(ty) * ty;
        // Skip cases within a hair of having no answer, where either result is right.
        const double discriminant = b * b - 4 * a * c;
        if (std::abs(a) < 200.0 || std::abs(discriminant) < 1e-4 * (b * b + std::abs(4 * a * c) + 1.0)) continue;
        double t = -1;
        if (discriminant > 0) {
            const double r = std::sqrt(discriminant), t1 = (-b - r) / (2 * a), t2 = (-b + r) / (2 * a);
            t = std::min(t1, t2) >= 0 ? std::min(t1, t2) : std::max(t1, t2);
        }
        check(got.valid == (t >= 0), "an answer exactly when there is one");
        if (!got.valid) { ++missed; continue; }
        if (t > 60.0) continue;   // far beyond any shell's three seconds
        ++met;
        check(std::abs(to_coord(got.time_to_impact) - t) < 0.002 + 1e-4 * t, "the same time to impact");
        const double ax = tx + vx * t, ay = ty + vy * t;
        check(std::hypot(to_coord(got.aim_x) - ax, to_coord(got.aim_y) - ay) < 1.0, "the same aim point");
    }
    check(met > 8000 && missed > 200, "both kinds of case were covered");
    // A place that is not a number cannot be passed in any more: test_combat_timing.cpp checks
    // that such a unit fires nothing.
    const auto whole = [](int value) { return Fixed::from_int(value); };
    const InterceptSolution far_fast =
        calculator.calculate_intercept(whole(0), whole(0), whole(400), whole(30000), whole(30000), whole(-390), whole(0));
    check(far_fast.valid && far_fast.time_to_impact > Fixed::zero(), "a distant fast target does not overflow the arithmetic");
}
