#pragma once

// Firing a shell from the plain numbers a test writes.

#include <cstdint>

#include "support/combat_rig.hpp"
#include "fx.hpp"

// The tick of its flight on which a shell that lasts this long expires, counted as the game has
// always counted it: 0.05f added each tick, so 3 s is the 61st (combat::shell_lifetime_ticks()).
inline std::uint32_t flight_ticks(float seconds) {
    float alive = 0.0f;
    std::uint32_t ticks = 0;
    do {
        alive += 0.05f;
        ++ticks;
    } while (alive < seconds);
    return ticks;
}

template <class Shells>   // a ShellRig, which may be a view made in the call
inline void fire_shell(Shells&& shells, float x, float y, float velocity_x, float velocity_y, float speed,
                       rts::Amount damage, float blast_radius, float seconds, rts::FactionId side, bool hits_ground = true,
                       bool hits_air = false, float ceiling = 15000.0f) {
    shells.spawn(fx(x), fx(y), fx(velocity_x), fx(velocity_y), fx(speed), damage,
                 fx(blast_radius), flight_ticks(seconds), side, hits_ground, hits_air, fx(ceiling));
}
