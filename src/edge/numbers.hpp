#pragma once

// Numbers at the host edge: the one place outside the simulation that turns its Fixed, Amount and
// binary angles into floating point for the bridge and tools, and turns a host's floating point back
// into them. The simulation never includes this file. Header only.

#include <cstdint>
#include <optional>

#include "mow/sim/amount.hpp"
#include "mow/sim/fixed.hpp"
#include "mow/sim/ticks.hpp"
#include "mow/sim/trig.hpp"

namespace rts::edge {

// For views: the nearest float (a conversion and an exact division by 2^16).
inline float to_float(mow::sim::Fixed value) {
    return static_cast<float>(value.raw()) / static_cast<float>(65536);
}
inline float to_float(mow::sim::Amount value) {
    return static_cast<float>(static_cast<double>(value.raw()) / 1.0e6);
}

// A heading in radians in (-pi, pi], the range atan2 gives: a half turn is +pi.
inline float radians(mow::sim::Angle angle) {
    if (angle.turn32 == 0x80000000u) return static_cast<float>(3.14159265358979323846);
    return static_cast<float>(static_cast<std::int32_t>(angle.turn32)) * static_cast<float>(6.283185307179586 / 4294967296.0);
}

// How long a count of ticks lasts, in milliseconds.
inline float ms_of_ticks(std::uint32_t ticks) {
    return static_cast<float>(ticks) * static_cast<float>(mow::sim::kTickMilliseconds);
}

// The fewest whole ticks that last at least `ms`: the tick a countdown of `ms`, 50 at a time, ends
// on. Nothing for zero, a negative or NaN; very long spans stop at about 1.6 years of ticks.
inline std::uint32_t ticks_covering(float ms) {
    if (!(ms > 0)) return 0;
    if (ms >= static_cast<float>(5.0e10)) return 1000000000u;
    auto ticks = static_cast<std::uint32_t>(ms / static_cast<float>(mow::sim::kTickMilliseconds));
    if (ms_of_ticks(ticks) < ms) ++ticks;
    return ticks;
}

namespace detail {
// value * scale to the nearest whole number, halves away from zero. Nothing for NaN, an infinity or
// anything the 64-bit types would have to saturate.
inline std::optional<std::int64_t> scaled_raw(double value, double scale) {
    const double scaled = value * scale;
    if (!(scaled > -9.0e18 && scaled < 9.0e18)) return std::nullopt;   // also false for NaN
    return scaled >= 0 ? static_cast<std::int64_t>(scaled + 0.5) : -static_cast<std::int64_t>(-scaled + 0.5);
}
}  // namespace detail

// A host's number as the nearest Fixed or Amount (halves away from zero), or nothing if it is not
// a usable one. A caller must refuse the order on nothing: there is no value to put in its place
// (a zero would be an order to the middle of the map).
inline std::optional<mow::sim::Fixed> fixed_from(double value) {
    const auto raw = detail::scaled_raw(value, 65536.0);
    if (!raw) return std::nullopt;
    return mow::sim::Fixed::from_raw(*raw);
}
// The same, rounded toward minus infinity or plus infinity, for a position a grid is asked about
// (it must not cross a cell edge) and for a reach that must not shrink.
inline std::optional<mow::sim::Fixed> fixed_floor_from(double value) {
    const double scaled = value * 65536.0;
    if (!(scaled > -9.0e18 && scaled < 9.0e18)) return std::nullopt;   // also false for NaN
    auto raw = static_cast<std::int64_t>(scaled);
    if (scaled < static_cast<double>(raw)) --raw;
    return mow::sim::Fixed::from_raw(raw);
}
inline std::optional<mow::sim::Fixed> fixed_ceil_from(double value) {
    const auto negated = fixed_floor_from(-value);
    if (!negated) return std::nullopt;
    return -*negated;
}
inline std::optional<mow::sim::Amount> amount_from(double value) {
    const auto raw = detail::scaled_raw(value, 1.0e6);
    if (!raw) return std::nullopt;
    return mow::sim::Amount::from_raw(*raw);
}

// For content, tools, benchmarks and tests, with figures they have checked or made themselves.
// These never refuse: a number past the end of the type stops at that end, and NaN is zero. An
// order or any other figure a player or the engine gives must NOT come this way: use the
// functions above, which refuse it.
namespace detail {
template <class Number>
Number stopped_at_the_ends(const std::optional<Number>& number, double value) {
    if (number) return *number;
    if (value > 0) return Number::max();
    if (value < 0) return Number::min();
    return Number::zero();   // NaN
}
}  // namespace detail

inline mow::sim::Fixed clamped_fixed(float value) { return detail::stopped_at_the_ends(fixed_from(value), value); }
inline mow::sim::Fixed clamped_fixed_floor(float value) {
    return detail::stopped_at_the_ends(fixed_floor_from(value), value);
}
inline mow::sim::Fixed clamped_fixed_ceil(float value) { return -clamped_fixed_floor(-value); }
// A figure already held in single precision.
inline mow::sim::Amount clamped_amount(float value) { return detail::stopped_at_the_ends(amount_from(value), value); }
// A decimal figure from a data file, before it is ever a float: exact for up to six decimals.
inline mow::sim::Amount clamped_amount_from_data(double value) {
    return detail::stopped_at_the_ends(amount_from(value), value);
}

}  // namespace rts::edge
