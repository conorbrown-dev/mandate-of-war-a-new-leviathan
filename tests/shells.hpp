#pragma once

// Firing a shell from the plain numbers a test writes.

#include <cstdint>

#include "combat/projectile_manager.hpp"

// The tick of its flight on which a shell that lasts this long expires, counted as the game has
// always counted it: 0.05f added each tick, so 3 s is the 61st (combat::kShellLifetimeTicks).
inline std::uint32_t flight_ticks(float seconds) {
    float alive = 0.0f;
    std::uint32_t ticks = 0;
    do {
        alive += 0.05f;
        ++ticks;
    } while (alive < seconds);
    return ticks;
}

inline void fire_shell(rts::ProjectileManager& shells, float x, float y, float velocity_x, float velocity_y, float speed,
                       rts::Amount damage, float blast_radius, float seconds, rts::FactionId side, bool hits_ground = true,
                       bool hits_air = false, float ceiling = 15000.0f) {
    using rts::to_fixed;
    shells.spawn(to_fixed(x), to_fixed(y), to_fixed(velocity_x), to_fixed(velocity_y), to_fixed(speed), damage,
                 to_fixed(blast_radius), flight_ticks(seconds), side, hits_ground, hits_air, to_fixed(ceiling));
}
