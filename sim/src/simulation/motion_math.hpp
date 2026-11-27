#pragma once

// The vector and angle arithmetic of movement (S17): lengths, distance tests, headings and
// per-tick steps, all in Fixed and binary angles, with no C library.

#include <cstdint>

#include "mow/sim/fixed.hpp"
#include "mow/sim/ticks.hpp"
#include "mow/sim/trig.hpp"
#include "simulation/coord.hpp"

namespace rts::motion {

using mow::sim::Angle;

// Below this many raw units on each axis, x*x + y*y fits in 64 bits (about 46 km).
inline constexpr std::uint64_t kExactLimit = 3037000499u;

inline std::uint64_t magnitude_of(Fixed v) {
    return v.raw() < 0 ? static_cast<std::uint64_t>(-v.raw()) : static_cast<std::uint64_t>(v.raw());
}

// The length of (x, y), rounded down to 1/65536. Squared in whole raw units rather than as Fixed
// values, which would drop the square of anything shorter than 4 mm to zero.
inline Fixed length(Fixed x, Fixed y) {
    const std::uint64_t ax = magnitude_of(x), ay = magnitude_of(y);
    if (ax > kExactLimit || ay > kExactLimit) return mow::sim::length(x, y);
    return Fixed::from_raw(static_cast<std::int64_t>(mow::sim::isqrt_u64(ax * ax + ay * ay)));
}

// -1, 0 or 1 as the distance (x, y) is less than, equal to or more than `reach`, exactly.
inline int compare_distance(Fixed x, Fixed y, Fixed reach) {
    if (reach < Fixed::zero()) return 1;
    const std::uint64_t ax = magnitude_of(x), ay = magnitude_of(y), r = magnitude_of(reach);
    if (ax > kExactLimit || ay > kExactLimit || r > kExactLimit) {
        const Fixed far = mow::sim::length(x, y);
        return far < reach ? -1 : (far == reach ? 0 : 1);
    }
    const std::uint64_t squared = ax * ax + ay * ay, limit = r * r;
    return squared < limit ? -1 : (squared == limit ? 0 : 1);
}
inline bool closer_than(Fixed x, Fixed y, Fixed reach) { return compare_distance(x, y, reach) < 0; }
// Whether (x, y) is strictly shorter than (ox, oy), exactly.
inline bool squared_less(Fixed x, Fixed y, Fixed ox, Fixed oy) {
    const std::uint64_t ax = magnitude_of(x), ay = magnitude_of(y), bx = magnitude_of(ox), by = magnitude_of(oy);
    if (ax > kExactLimit || ay > kExactLimit || bx > kExactLimit || by > kExactLimit) {
        return mow::sim::length(x, y) < mow::sim::length(ox, oy);
    }
    return ax * ax + ay * ay < bx * bx + by * by;
}
inline bool within(Fixed x, Fixed y, Fixed reach) { return compare_distance(x, y, reach) <= 0; }

// What a per-second amount adds in one tick. Dividing by the tick rate is exact for whole numbers
// of metres per second, where multiplying by 0.05 (not a binary fraction) would not be.
inline Fixed per_tick(Fixed per_second) {
    return per_second / Fixed::from_int(static_cast<std::int64_t>(mow::sim::kTicksPerSecond));
}

// A binary angle as radians in (-pi, pi]: 2*pi*2^28 is 1686629713.
inline Fixed radians_of(Angle angle) {
    if (angle.turn32 == 0x80000000u) return Fixed::from_raw(205887);   // +pi
    const std::int64_t turns = static_cast<std::int32_t>(angle.turn32);
    return Fixed::from_raw((turns * std::int64_t{1686629713} + (std::int64_t{1} << 43)) >> 44);
}

// Radians (within a few turns) as a binary angle: 2^32 / (2*pi) is 683565276.
inline Angle angle_of(Fixed radians) {
    const std::int64_t turns = (radians.raw() * std::int64_t{683565276} + (std::int64_t{1} << 15)) >> 16;
    return Angle::from_raw(static_cast<std::uint32_t>(static_cast<std::uint64_t>(turns)));
}

// How far an orbit of this radius turns in one tick at this speed, straight to a binary angle:
// going through radians per tick (about 0.005) would lose three digits of it.
inline Angle orbit_step(Fixed speed, Fixed radius) {
    if (radius <= Fixed::zero()) return Angle::zero();
    const std::int64_t per_second = speed.raw() * std::int64_t{683565276} / radius.raw();
    return Angle::from_raw(static_cast<std::uint32_t>(static_cast<std::uint64_t>(
        per_second / static_cast<std::int64_t>(mow::sim::kTicksPerSecond))));
}

// `part` equal shares of the way round a circle cut into `parts` (parts > 0), rounded down to a
// binary-angle unit. Integer arithmetic, so quarters and eighths are exact.
inline Angle turn_fraction(std::uint32_t part, std::uint32_t parts) {
    return Angle::from_raw(static_cast<std::uint32_t>((static_cast<std::uint64_t>(part) << 32) / parts));
}

// The bearing of spot `number` in a golden-angle spiral, which keeps spots that are placed one
// after another apart: `number` golden angles, 0.3819660113 of a turn each. In binary angles the
// whole turns drop out exactly, however large the number.
inline Angle golden_spiral(std::uint32_t number) {
    constexpr std::uint32_t kGoldenTurn = 1640531527u;   // 2^32 * (3 - sqrt 5) / 2, to the nearest
    return Angle::from_raw(number * kGoldenTurn);
}

// Which cell of a grid with cells `cell_metres` wide a coordinate is in: floor(value / cell),
// exact (the conversion rounds down, so a point never crosses a cell edge).
inline std::int64_t grid_cell(Coord value, int cell_metres) {
    const std::int64_t at = to_fixed_floor(value).raw();
    const std::int64_t cell = std::int64_t{cell_metres} * Fixed::kOneRaw;
    std::int64_t index = at / cell;
    if (at % cell != 0 && at < 0) --index;
    return index;
}

// The distance between two points given at the Coord edge, and whether it is within `reach`
// (exact: squared, with no square root).
inline Coord distance_between(Coord ax, Coord ay, Coord bx, Coord by) {
    return to_coord(motion::length(to_fixed(bx) - to_fixed(ax), to_fixed(by) - to_fixed(ay)));
}
inline bool in_reach(Coord ax, Coord ay, Coord bx, Coord by, Coord reach) {
    return within(to_fixed(bx) - to_fixed(ax), to_fixed(by) - to_fixed(ay), to_fixed(reach));
}

// The point a `fraction` (0 to 1) of the way from `a` to `b`, on one axis. Plain arithmetic, which
// every machine rounds alike; std::lerp's formula is the library's own and may not be.
inline Coord along(Coord a, Coord b, Coord fraction) { return a + (b - a) * fraction; }

// The point `step` of `count` equal steps from `a` to `b`, on one axis: a + (b - a) * step / count,
// multiplied before it is divided and rounded once, to 1/65536 with halves away from zero. (A 16-bit
// fraction times 40 km is out by up to 0.3 m.) Step 0 is `a` and step `count` is `b` exactly; other
// steps are not clamped. With no steps to count (count <= 0) it is `b`.
inline Fixed along(Fixed a, Fixed b, std::int64_t step, std::int64_t count) {
    if (count <= 0) return b;
    return a + mow::sim::mul_div(b - a, step, count);
}

struct PlanarPoint {
    Fixed x, y;
};

namespace detail {
using Wide = mow::sim::detail::U128;
inline bool wide_less(Wide a, Wide b) { return a.hi < b.hi || (a.hi == b.hi && a.lo < b.lo); }
inline Wide wide_add(Wide a, Wide b) {
    const std::uint64_t lo = a.lo + b.lo;
    return Wide{a.hi + b.hi + (lo < a.lo ? 1u : 0u), lo};
}
inline Wide wide_subtract(Wide a, Wide b) { return Wide{a.hi - b.hi - (a.lo < b.lo ? 1u : 0u), a.lo - b.lo}; }
}  // namespace detail

// The point of the segment from a to b nearest to p. Each axis is the offset delta * dot / length
// squared, with that product held in 128 bits and divided once, so it is the exact answer rounded to
// 1/65536 (halves away from a) for segments up to 46 km on each axis; longer ones give up low bits
// of the ratio. Before the start it is a, past the end b, and a segment of no length is a. To test
// how near p is, pass p minus this point to within() or length().
inline PlanarPoint nearest_on_segment(Fixed px, Fixed py, Fixed ax, Fixed ay, Fixed bx, Fixed by) {
    const Fixed dx = bx - ax, dy = by - ay, ox = px - ax, oy = py - ay;
    // Above kExactLimit the squared length leaves 64 bits: both sides of dot / squared then drop
    // the same low bits.
    int shift = 0;
    while ((magnitude_of(dx) >> shift) > kExactLimit || (magnitude_of(dy) >> shift) > kExactLimit) ++shift;
    const std::uint64_t sx = magnitude_of(dx) >> shift, sy = magnitude_of(dy) >> shift;
    const std::uint64_t squared = sx * sx + sy * sy;
    if (squared == 0) return {ax, ay};

    // dot = (p - a) . (b - a), as a sign and a 128-bit magnitude.
    const detail::Wide term_x = mow::sim::detail::mul_u64(magnitude_of(ox) >> shift, sx);
    const detail::Wide term_y = mow::sim::detail::mul_u64(magnitude_of(oy) >> shift, sy);
    const bool minus_x = (ox < Fixed::zero()) != (dx < Fixed::zero());
    const bool minus_y = (oy < Fixed::zero()) != (dy < Fixed::zero());
    detail::Wide dot{};
    bool negative = minus_x;
    if (minus_x == minus_y) {
        dot = detail::wide_add(term_x, term_y);
    } else if (detail::wide_less(term_x, term_y)) {
        dot = detail::wide_subtract(term_y, term_x);
        negative = minus_y;
    } else {
        dot = detail::wide_subtract(term_x, term_y);
    }
    if (negative || (dot.hi == 0 && dot.lo == 0)) return {ax, ay};
    if (dot.hi != 0 || dot.lo >= squared) return {bx, by};

    const auto offset = [&](Fixed delta) {
        // At most |delta|, as dot < squared.
        const auto raw = static_cast<std::int64_t>(mow::sim::detail::muldiv_u64(magnitude_of(delta), dot.lo, squared));
        return Fixed::from_raw(delta < Fixed::zero() ? -raw : raw);
    };
    return {ax + offset(dx), ay + offset(dy)};
}

// The smallest whole number not below `value`: how many steps cover a length.
inline std::int64_t ceil_to_int(Coord value) { return -(-to_fixed_ceil(value)).floor_int(); }

} // namespace rts::motion
