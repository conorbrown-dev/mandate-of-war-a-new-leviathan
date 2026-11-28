#pragma once
// What a unit carries while it is under orders to fire. Plain data (combat/combat_manager.cpp acts on it).

#include "ecs/entity.hpp"
#include "simulation/number_types.hpp"

namespace rts {

struct FireSolution {
    EntityId target_id;
    Fixed aim_x;
    Fixed aim_y;
    Fixed projectile_speed;
    Amount damage;
    Fixed aoe_radius;
    Fixed lead_bias;
    bool valid;
};

// The shot a unit is lining up.
struct PendingFire {
    FireSolution shot{};
};

// The unit was ordered to attack one specific target: the one its PendingFire names.
struct AttackOrder {};

}  // namespace rts
