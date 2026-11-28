#pragma once

#include <cstdint>

#include "simulation/number_types.hpp"

namespace rts {

// A weapon reaches this altitude unless its unit data says otherwise (balance.json,
// weapons.default_ceiling_m). Ordinary aircraft fly below it; only strategic recon flies above it.
Fixed default_weapon_ceiling();

struct Weapon {
    Amount damage;
    Fixed range;             // metres
    // Ticks between shots (S18: whole ticks; see combat/legacy_timing.hpp).
    uint32_t reload_ticks;
    Fixed projectile_speed;  // metres a second
    Fixed lead_bias;
    Fixed aoe_radius;        // metres
    // Ticks until it can fire again.
    uint32_t cooldown_ticks;
    // What it can engage: targets on the ground (or water), aircraft in flight.
    bool hits_ground = true;
    bool hits_air = false;
    // Highest target altitude this weapon can engage, in metres.
    Fixed max_target_altitude = default_weapon_ceiling();
};

} // namespace rts
