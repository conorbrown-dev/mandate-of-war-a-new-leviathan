#pragma once

#include <cstdint>

#include "simulation/coord.hpp"

namespace rts {

// A weapon reaches this altitude unless its unit data says otherwise. Ordinary
// aircraft fly below it; only strategic recon flies above it.
constexpr Coord DEFAULT_WEAPON_CEILING_METERS = 15000.0f;

struct Weapon {
    Amount damage;
    Coord range;
    Coord fire_rate;
    Coord last_fired;
    Coord projectile_speed;
    Coord lead_bias;
    Coord aoe_radius;
    // Ticks until it can fire again (S18: whole ticks; see combat/legacy_timing.hpp).
    uint32_t cooldown_ticks;
    // What it can engage: targets on the ground (or water), aircraft in flight.
    bool hits_ground = true;
    bool hits_air = false;
    // Highest target altitude this weapon can engage, in metres.
    Coord max_target_altitude = DEFAULT_WEAPON_CEILING_METERS;
};

} // namespace rts
