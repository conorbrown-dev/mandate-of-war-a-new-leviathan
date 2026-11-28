#pragma once

#include <cstdint>

#include "mow/sim/amount.hpp"
#include "mow/sim/fixed.hpp"
#include "mow/sim/ticks.hpp"
#include "mow/sim/trig.hpp"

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
using Amount = mow::sim::Amount;

// One tick as the legacy arithmetic writes it: 50 ms and 0.05 s. Rules take no time delta; a call
// is one tick. (S24 replaces these with per-tick amounts.)
inline constexpr Coord kTickMs = static_cast<Coord>(mow::sim::kTickMilliseconds);
inline constexpr Coord kTickSeconds = kTickMs / 1000;   // the whole number becomes the same Coord

// How long a count of ticks lasts, in milliseconds.
inline Coord ms_of_ticks(std::uint32_t ticks) { return static_cast<Coord>(ticks) * kTickMs; }

// The fewest whole ticks that last at least `ms`: the tick a countdown of `ms`, 50 at a time, ends
// on. Nothing for zero, a negative or NaN; very long spans stop at about 1.6 years of ticks.
inline std::uint32_t ticks_covering(Coord ms) {
    if (!(ms > 0)) return 0;
    if (ms >= static_cast<Coord>(5.0e10)) return 1000000000u;
    auto ticks = static_cast<std::uint32_t>(ms / kTickMs);
    if (ms_of_ticks(ticks) < ms) ++ticks;
    return ticks;
}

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

// Coord to Fixed rounding toward minus infinity (or plus infinity). Used where the result is
// floor-divided into cells: floor(floor(v) / cell) is the same cell as floor(v / cell) exactly, so
// a point is never moved across a cell edge by the conversion. NaN is 0.
inline Fixed to_fixed_floor(Coord value) {
    if (!(value == value)) return Fixed::zero();
    const auto scaled = value * 65536.0;
    if (scaled >= 9.0e18) return Fixed::max();
    if (scaled <= -9.0e18) return Fixed::min();
    std::int64_t raw = static_cast<std::int64_t>(scaled);
    if (scaled < static_cast<decltype(scaled)>(raw)) --raw;
    return Fixed::from_raw(raw);
}
inline Fixed to_fixed_ceil(Coord value) { return -to_fixed_floor(-value); }

// A position still in Coord, as the navigation grid is asked about it: rounded down, so that it
// never crosses a cell edge. One that is not a number is off every map (to_fixed would call it 0).
inline Fixed grid_query(Coord value) { return value == value ? to_fixed_floor(value) : Fixed::max(); }

// Fixed to Coord: the nearest representable value (a conversion and an exact division by 2^16).
inline Coord to_coord(Fixed value) {
    return static_cast<Coord>(value.raw()) / static_cast<Coord>(65536);
}

// A float quantity at the edge of the converted rules (a map value, an earthworks estimate, unit
// data still read as float), as the nearest millionth. Exact for whole numbers up to 16 million and
// for decimals below about 8; a larger decimal has already lost digits as a float (77.6 is
// 77.599998), so read those with amount_from_data. Scaling in the wider type and rounding by integer
// addition is the same everywhere.
inline Amount to_amount(Coord value) {
    if (!(value == value)) return Amount::zero();
    const auto scaled = value * 1.0e6;
    if (scaled >= 9.0e18) return Amount::max();
    if (scaled <= -9.0e18) return Amount::min();
    return Amount::from_raw(scaled >= 0 ? static_cast<std::int64_t>(scaled + 0.5)
                                        : -static_cast<std::int64_t>(-scaled + 0.5));
}
// A number as the data file's parser gives it, before it is ever a float: exact for up to six
// decimals.
inline Amount amount_from_data(decltype(1.0e6) value) {
    if (!(value == value)) return Amount::zero();
    const auto scaled = value * 1.0e6;
    if (scaled >= 9.0e18) return Amount::max();
    if (scaled <= -9.0e18) return Amount::min();
    return Amount::from_raw(scaled >= 0 ? static_cast<std::int64_t>(scaled + 0.5)
                                        : -static_cast<std::int64_t>(-scaled + 0.5));
}
// For views and the code still in float: the nearest representable value.
inline Coord to_coord(Amount value) {
    return static_cast<Coord>(static_cast<decltype(1.0e6)>(value.raw()) / 1.0e6);
}

// Radians (a heading, as the legacy code keeps it) to the binary angle the trig tables use: 2^32 is
// one turn and any number of whole turns wraps to the same angle. NaN is 0.
inline mow::sim::Angle to_angle(Coord radians) {
    if (!(radians == radians)) return mow::sim::Angle::zero();
    const auto turns = radians * 0.15915494309189535;   // 1 / (2 pi)
    auto whole = static_cast<std::int64_t>(turns);
    if (turns < static_cast<decltype(turns)>(whole)) --whole;
    const auto fraction = turns - static_cast<decltype(turns)>(whole);   // [0, 1)
    return mow::sim::Angle::from_raw(static_cast<std::uint32_t>(static_cast<std::uint64_t>(fraction * 4294967296.0 + 0.5)));
}

// A binary angle to radians in (-pi, pi], the range atan2 gives: a half turn is +pi.
inline Coord to_radians(mow::sim::Angle angle) {
    if (angle.turn32 == 0x80000000u) return static_cast<Coord>(3.14159265358979323846);
    return static_cast<Coord>(static_cast<std::int32_t>(angle.turn32)) * static_cast<Coord>(6.283185307179586 / 4294967296.0);
}

} // namespace rts
