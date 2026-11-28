#pragma once

#include <cstdint>

#include "simulation/number_types.hpp"

namespace rts {

// A weapon reaches this altitude unless its unit data says otherwise. Ordinary
// aircraft fly below it; only strategic recon flies above it.
inline constexpr Fixed DEFAULT_WEAPON_CEILING_METERS = Fixed::from_int(15000);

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
    Fixed max_target_altitude = DEFAULT_WEAPON_CEILING_METERS;
};

} // namespace rts
