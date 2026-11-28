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
// The user chose to keep it when combat was converted (S18, 2026-11-26). This file is the only
// place it lives: it counts the old way, in whole numbers (legacy::Single does single-precision
// arithmetic exactly as the old code's machine did), and everything else counts whole ticks.
//
// To make the data's timing real, replace both counts with "seconds * 20, rounded up" and the
// shell's lifetime with 60. That is a balance change and should be made, checked and approved as
// one. (S25 can instead write the tick counts into the unit data.)

#include <cstdint>

#include "data/balance_rules.hpp"
#include "mow/sim/amount.hpp"
#include "mow/sim/fixed.hpp"
#include "simulation/legacy_single.hpp"

namespace rts::combat {

// An hour of ticks: no reload is longer, and a nonsense value cannot loop for ever.
inline constexpr std::uint32_t kMostTimerTicks = 72000;

// How many ticks a shell flies at most: one more than its nominal flight time (balance.json,
// weapons.shell_flight_seconds), because the float countdown made a 3 s shell expire on its 61st
// tick, and the user chose to keep that.
inline std::uint32_t shell_lifetime_ticks() { return balance_rules().weapons.shell_flight_ticks + 1; }

// A time in seconds as unit data writes it (up to six decimals), as single precision holds it:
// what the old countdown started from.
inline legacy::Single data_seconds(mow::sim::Amount seconds) {
    return legacy::Single::from_ratio(seconds.raw(), mow::sim::Amount::kOneRaw);
}

// Ticks until a reload of `seconds` is over. Zero or negative is ready at once.
inline std::uint32_t reload_ticks(legacy::Single seconds) {
    const legacy::Single tick = legacy::Single::from_ratio(1, 20);
    legacy::Single left = seconds;
    std::uint32_t ticks = 0;
    while (left > legacy::Single() && ticks < kMostTimerTicks) {
        left = left - tick;
        ++ticks;
    }
    return ticks;
}

// Ticks before a new unit's first shot. A per-unit share of the reload, from a quarter of it to
// all of it, keeps an army from firing as one volley (which would put every target search on the
// same tick): seconds * (0.25 + 0.75 * (id % 97) / 96), each step rounded to single precision.
inline std::uint32_t first_shot_ticks(legacy::Single reload_seconds, std::uint32_t entity_id) {
    using legacy::Single;
    const Single share = Single::from_ratio(1, 4) +
        Single::from_ratio(3, 4) * Single::from_int(entity_id % 97u) / Single::from_int(96);
    return reload_ticks(reload_seconds * share);
}

// A place as single precision holds it: 2 mm steps at 28 km, 4 mm at 40 km. The floating-point
// combat kept aim points and shells at this resolution, and which tick a shell strikes on can turn
// on the last millimetre (two of the pinned led shots at 28 km struck a tick early without it).
// Positions are Fixed now, but each movement step still ends on that same grid (see
// movement/movement_system.cpp); remove the two together, as a rule change.
inline mow::sim::Fixed held_single(mow::sim::Fixed value) { return legacy::Single::from_fixed(value).to_fixed(); }

}  // namespace rts::combat
