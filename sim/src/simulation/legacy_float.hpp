#pragma once

// What movement's old single-precision fields did to a number, in whole numbers.
//
// Positions, velocities, headings and the flight plans were float until S24b-3 5E. Each function
// here is one of the roundings that storage made, so that the change of type could be checked
// against the old build to the bit. Like legacy_single.hpp, which they are built on, these are not
// for new rules: a use that is left is one whose removal would change a finishing tick, a layout,
// what an order puts on the wire or a pinned combat outcome.

#include <cstdint>

#include "mow/sim/fixed.hpp"
#include "simulation/legacy_single.hpp"

namespace rts::legacy {

// The number as a float field held it: rounded to 24 bits, then to the nearest 1/65536 (which
// changes nothing from 128 m up, where single precision is already coarser). The sum or difference
// of two held numbers, held again, is their single-precision sum.
inline mow::sim::Fixed held(mow::sim::Fixed value) { return Single::from_fixed(value).to_fixed(); }

// Whether (dx, dy) is no longer than `reach` as a test written in single precision answered:
// dx * dx + dy * dy <= reach * reach, every step rounded. `dx` and `dy` are differences of held
// numbers.
inline bool single_within(mow::sim::Fixed dx, mow::sim::Fixed dy, mow::sim::Fixed reach) {
    const Single x = Single::from_fixed(dx), y = Single::from_fixed(dy), r = Single::from_fixed(reach);
    return x * x + y * y <= r * r;
}

}  // namespace rts::legacy
