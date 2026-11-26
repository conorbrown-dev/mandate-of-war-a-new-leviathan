#pragma once

#include <cstdint>

#include "mow/sim/fixed.hpp"

namespace rts {

// The scalar type of a position or distance at the edge of the converted modules.
//
// The legacy simulation is still in floating point, so for now this is float,
// and it is the ONE place that says so for this code. Stage D (S15 to S24)
// converts the rules module by module: a converted module keeps its state and does
// all its arithmetic in mow::sim::Fixed, and speaks Coord only at its edge through
// the two functions below. When the last caller is converted, S24 changes this
// alias to Fixed, the two functions become the identity, and the compiler shows
// every remaining spot. New code writes Coord, never float.
using Coord = float;

using Fixed = mow::sim::Fixed;

// True for a number that is neither infinite nor NaN (inf - inf and NaN - NaN are not zero).
inline bool is_finite(Coord value) { return value - value == 0; }

// Coord to Fixed: nearest 1/65536, halves away from zero, saturating, NaN is 0. Scaling by a
// power of two is exact and the rounding is by integer addition, so every machine agrees.
inline Fixed to_fixed(Coord value) {
    if (!(value == value)) return Fixed::zero();
    const auto scaled = value * 65536.0;
    if (scaled >= 9.0e18) return Fixed::max();
    if (scaled <= -9.0e18) return Fixed::min();
    const std::int64_t raw = scaled >= 0 ? static_cast<std::int64_t>(scaled + 0.5)
                                         : -static_cast<std::int64_t>(-scaled + 0.5);
    return Fixed::from_raw(raw);
}

// Fixed to Coord: the nearest representable value (a conversion and an exact division by 2^16).
inline Coord to_coord(Fixed value) {
    return static_cast<Coord>(value.raw()) / static_cast<Coord>(65536);
}

} // namespace rts
