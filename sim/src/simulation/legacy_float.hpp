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
#include "mow/sim/trig.hpp"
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

namespace detail {

// size, rounded to 53 bits (nearest, halves to even), as size * 2^(shift) with the shift returned.
// `size` is the 128-bit hi:lo; the result fits 64 bits.
inline std::uint64_t round_to_53(std::uint64_t hi, std::uint64_t lo, int& shift) {
    int width = 0;
    for (std::uint64_t rest = hi != 0 ? hi : lo; rest != 0; rest >>= 1) ++width;
    if (hi != 0) width += 64;
    shift = width > 53 ? width - 53 : 0;
    if (shift == 0) return lo;
    // 0 < shift < 64: the numbers here are at most 86 bits wide.
    std::uint64_t kept = (lo >> shift) | (hi << (64 - shift));
    const std::uint64_t lost = lo & ((std::uint64_t{1} << shift) - 1), half = std::uint64_t{1} << (shift - 1);
    if (lost > half || (lost == half && (kept & 1) != 0)) ++kept;
    if (kept == (std::uint64_t{1} << 53)) {
        kept >>= 1;
        ++shift;
    }
    return kept;
}

// The old conversion of a fraction of a turn, quotient * 2^-scale (53 bits, 33 <= scale < 96), to a
// binary angle: times 2^32, plus a half, in double precision, cut to a whole number.
inline std::uint32_t angle_of_turns(std::uint64_t quotient, int scale) {
    // In units of 2^-(scale - 32): the half is 2^(scale - 33).
    const int half_bit = scale - 33;
    std::uint64_t hi = 0, lo = quotient;
    const std::uint64_t half = std::uint64_t{1} << half_bit;
    lo += half;
    if (lo < half) hi = 1;
    int shift = 0;
    const std::uint64_t sum = round_to_53(hi, lo, shift);
    const int drop = scale - 32 - shift;
    return static_cast<std::uint32_t>(drop >= 64 ? 0 : sum >> drop);
}

// The angle a float of radians was read as (the old to_angle): radians times 1 / (2 pi) in double
// precision, less its whole turns, times 2^32, rounded. `radians` is at most pi either way.
inline mow::sim::Angle angle_of_single_radians(Single radians) {
    const std::uint32_t bits = radians.bits();
    if (bits == 0) return mow::sim::Angle::zero();
    const bool negative = (bits & 0x80000000u) != 0;
    const std::uint64_t mantissa = (bits & 0x007FFFFFu) | 0x00800000u;
    const int exponent = static_cast<int>((bits >> 23) & 0xFFu) - 150;   // the value is mantissa * 2^exponent
    constexpr std::uint64_t kTurnsPerRadian = 0x145F306DC9C883u;        // times 2^-55: 0.15915494309189535
    const mow::sim::detail::U128 product = mow::sim::detail::mul_u64(mantissa, kTurnsPerRadian);
    int dropped = 0;
    const std::uint64_t turns = round_to_53(product.hi, product.lo, dropped);   // turns * 2^-scale
    const int scale = 55 - exponent - dropped;
    if (!negative) return mow::sim::Angle::from_raw(angle_of_turns(turns, scale));
    // Below nothing: one whole turn is added, 2^scale - turns, and that is rounded again.
    std::uint64_t hi = scale >= 64 ? std::uint64_t{1} << (scale - 64) : 0;
    std::uint64_t lo = scale >= 64 ? 0 : std::uint64_t{1} << scale;
    if (lo < turns) --hi;
    lo -= turns;
    int again = 0;
    const std::uint64_t fraction = round_to_53(hi, lo, again);
    return mow::sim::Angle::from_raw(angle_of_turns(fraction, scale - again));
}

}  // namespace detail

// An angle as a float of radians held it: to radians in (-pi, pi] at single precision (the old
// to_radians), and back (the old to_angle). It moves an angle by up to about 150 of its 2^32 steps.
inline mow::sim::Angle held_angle(mow::sim::Angle angle) {
    // pi, and 2 pi / 2^32, in single precision.
    const Single radians = angle.turn32 == 0x80000000u
        ? *Single::from_bits(0x40490FDBu)
        : Single::from_int(static_cast<std::int32_t>(angle.turn32)) * *Single::from_bits(0x30C90FDBu);
    return detail::angle_of_single_radians(radians);
}

// Whether the heading a float held was under one radian, headings lying in (-pi, pi] (the old
// `heading < 1.0f`). Held pi sits just past the half turn and held -pi just short of it, so the
// two are named; one radian is 683565276 of the 2^32 steps.
inline bool held_below_one_radian(mow::sim::Angle angle) {
    if (angle.turn32 == 0x8000003Cu) return false;   // pi
    if (angle.turn32 == 0x7FFFFFC4u) return true;    // -pi
    return static_cast<std::int32_t>(angle.turn32) < 683565276;
}

}  // namespace rts::legacy
