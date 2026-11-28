#pragma once

// How long a weapon reload and a shell's flight last, in ticks.
//
// The floating-point combat counted time with `0.05f` added or taken away each tick. 0.05 is not
// a binary fraction, so the little errors added up, and for 7 of the 13 reload times in the unit
// data the count ran one tick past what the data says: 0.25 s took 6 ticks rather than 5 (the
// rifle brigades fire 20% slower than written), 2.2 s took 45 rather than 44, and 1.2, 1.3, 1.5,
// 1.8 and 2.0 s likewise; a 3 s shell flew for 61 ticks rather than 60. The faction balance was
// tuned and checked on that timing.
//
// The user chose to keep it when combat was converted (S18, 2026-11-26). These two functions are
// the only place it lives: each counts the old way, once, and everything else counts whole
// ticks. They use plain float subtraction and addition, which every machine rounds alike.
//
// To make the data's timing real, replace both bodies with "seconds * 20, rounded up". That is a
// balance change and should be made, checked and approved as one. (S25 can instead write the
// tick counts into the unit data.)

#include <cstdint>

#include "simulation/coord.hpp"
#include "simulation/legacy_single.hpp"

namespace rts::combat {

// An hour of ticks: no reload or flight is longer, and a nonsense value cannot loop for ever.
inline constexpr std::uint32_t kMostTimerTicks = 72000;

// Ticks until a reload of `seconds` is over. Zero, negative or not-a-number is ready at once.
inline std::uint32_t reload_ticks(Coord seconds) {
    const Coord tick = static_cast<Coord>(0.05);
    Coord left = seconds;
    std::uint32_t ticks = 0;
    while (left > 0 && ticks < kMostTimerTicks) {
        left = left - tick;
        ++ticks;
    }
    return ticks;
}

// The tick of its flight on which a shell with this lifetime expires (it moves on the ones before).
inline std::uint32_t lifetime_ticks(Coord seconds) {
    const Coord tick = static_cast<Coord>(0.05);
    Coord alive = 0;
    std::uint32_t ticks = 0;
    do {
        alive = alive + tick;
        ++ticks;
    } while (alive < seconds && ticks < kMostTimerTicks);
    return ticks;
}

// A place as single precision holds it, in whole numbers: 2 mm steps at 28 km, 4 mm at 40 km.
// The floating-point combat kept aim points and shells at this resolution, and which tick a shell
// strikes on can turn on the last millimetre (two of the pinned led shots at 28 km struck a tick
// early without it). Remove it together with the single-precision positions it matches, as a rule
// change.
inline mow::sim::Fixed held_single(mow::sim::Fixed value) { return legacy::Single::from_fixed(value).to_fixed(); }

}  // namespace rts::combat
