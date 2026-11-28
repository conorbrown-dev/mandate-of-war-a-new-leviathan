#pragma once

// A test's figures as the simulation takes positions and lengths: the number at single precision,
// to the nearest 1/65536, which is what the tests' float arguments always became. And what the
// simulation shows, back as the floats the tests reason in.

#include <utility>
#include <vector>

#include "simulation/coord.hpp"
#include "simulation/motion_math.hpp"

inline rts::Fixed fx(float value) { return rts::to_fixed(value); }

// A test's place as the navigation and sight grids are asked about it: rounded down, so that it
// never crosses a cell edge, and off every map when it is not a number.
inline rts::Fixed fx_floor(float value) { return value == value ? rts::to_fixed_floor(value) : rts::Fixed::max(); }

inline float fl(rts::Fixed value) { return rts::to_coord(value); }
inline float fl(rts::Amount value) { return rts::to_coord(value); }
inline float fl(mow::sim::Angle value) { return rts::to_radians(value); }
inline std::vector<std::pair<float, float>> fl(const std::vector<std::pair<rts::Fixed, rts::Fixed>>& places) {
    std::vector<std::pair<float, float>> out;
    out.reserve(places.size());
    for (const auto& [x, y] : places) out.emplace_back(fl(x), fl(y));
    return out;
}

// How far apart two places are, as the simulation measures it.
inline float distance_between(float ax, float ay, float bx, float by) {
    return fl(rts::motion::length(fx(bx) - fx(ax), fx(by) - fx(ay)));
}
