#pragma once

// The data file parser's numbers as the simulation's own types.
//
// The parser (data/json_parser) still reads every number as floating point, and most lengths and
// speeds have always passed through single precision on the way in, which decides their last
// place. These are the conversions from it, and the one header that makes them. Step S25 replaces
// the parser with one that reads whole numbers and deletes this header; what takes its place has
// to give the same whole number for every shipped figure.
//
// For figures read from a data file or a saved record only. Nothing a player, a host or a rule
// works out comes this way, and no new rule may include this.

#include <cstdint>

#include "mow/sim/amount.hpp"
#include "mow/sim/fixed.hpp"
#include "mow/sim/trig.hpp"

namespace rts::data {

namespace detail {
// A scaled figure as a whole count: halves away from zero, stopping at the ends of 64 bits, and
// nothing for NaN. Rounding by integer addition is the same on every machine.
inline std::int64_t whole_count(double scaled) {
    if (scaled >= 9.0e18) return INT64_MAX;
    if (scaled <= -9.0e18) return -INT64_MAX;
    if (!(scaled > -9.0e18)) return 0;   // NaN
    return scaled >= 0 ? static_cast<std::int64_t>(scaled + 0.5) : -static_cast<std::int64_t>(-scaled + 0.5);
}
}  // namespace detail

// Whether a figure is still a number once single precision holds it.
inline bool finite_as_single(double value) {
    const auto single = static_cast<float>(value);
    const auto rest = single - single;   // zero for a number, NaN for an infinity or NaN
    return rest >= 0 && rest <= 0;
}

// A length, speed or other figure of geometry: the parser's number as single precision holds it,
// then to the nearest 1/65536, halves away from zero. Stops at the ends of Fixed; NaN is zero.
inline mow::sim::Fixed fixed_through_single(double value) {
    return mow::sim::Fixed::from_raw(detail::whole_count(static_cast<float>(value) * 65536.0));
}

// A figure for money, health, stores or a rate, before it is ever single precision: straight to
// whole millionths, exact for up to six decimals. Stops at the ends of Amount; NaN is zero.
inline mow::sim::Amount amount_from_data(double value) {
    return mow::sim::Amount::from_raw(detail::whole_count(value * 1.0e6));
}

// An angle the data gives in radians, as single precision holds it, to the binary angle the trig
// tables use: 2^32 is one turn and any number of whole turns wraps to the same angle. NaN is zero.
inline mow::sim::Angle angle_through_single(double radians) {
    const auto single = static_cast<float>(radians);
    if (!(single >= 0 || single < 0)) return mow::sim::Angle::zero();   // NaN
    const auto turns = single * 0.15915494309189535;   // 1 / (2 pi)
    auto whole = static_cast<std::int64_t>(turns);
    if (turns < static_cast<double>(whole)) --whole;
    const auto fraction = turns - static_cast<double>(whole);   // [0, 1)
    return mow::sim::Angle::from_raw(static_cast<std::uint32_t>(static_cast<std::uint64_t>(fraction * 4294967296.0 + 0.5)));
}

}  // namespace rts::data
