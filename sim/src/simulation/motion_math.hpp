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

// The smallest whole number not below `value`: how many steps cover a length.
inline std::int64_t ceil_to_int(Coord value) { return -(-to_fixed_ceil(value)).floor_int(); }

} // namespace rts::motion
