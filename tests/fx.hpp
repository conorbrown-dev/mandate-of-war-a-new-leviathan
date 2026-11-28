#pragma once

// A test's figures as the simulation takes positions and lengths: the number at single precision,
// to the nearest 1/65536, which is what the tests' float arguments always became. And what the
// simulation shows, back as the floats the tests reason in.

#include <cstdint>
#include <utility>
#include <vector>

#include "edge/numbers.hpp"
#include "simulation/number_types.hpp"
#include "simulation/motion_math.hpp"

// A number past the end of Fixed stops there and NaN is zero (rts::edge::clamped_fixed).
inline rts::Fixed fx(float value) { return rts::edge::clamped_fixed(value); }

// The same, rounded down or up.
inline rts::Fixed fx_down(float value) { return rts::edge::clamped_fixed_floor(value); }
inline rts::Fixed fx_up(float value) { return rts::edge::clamped_fixed_ceil(value); }

// A test's place as the navigation and sight grids are asked about it: rounded down, so that it
// never crosses a cell edge, and off every map when it is not a number.
inline rts::Fixed fx_floor(float value) { return value == value ? fx_down(value) : rts::Fixed::max(); }

// A figure of money, health, stores or a rate: one a test holds as a float, or a decimal as the
// data files write it.
inline rts::Amount fx_amount(float value) { return rts::edge::clamped_amount(value); }
inline rts::Amount fx_data_amount(double value) { return rts::edge::clamped_amount_from_data(value); }

// Radians to the binary angle the trig tables use: 2^32 is one turn, any number of whole turns
// wraps to the same angle, and NaN is zero. (A heading in radians is never an order.)
inline mow::sim::Angle fx_angle(float radians) {
    if (!(radians == radians)) return mow::sim::Angle::zero();
    const double turns = radians * 0.15915494309189535;   // 1 / (2 pi)
    auto whole = static_cast<std::int64_t>(turns);
    if (turns < static_cast<double>(whole)) --whole;
    const double fraction = turns - static_cast<double>(whole);   // [0, 1)
    return mow::sim::Angle::from_raw(static_cast<std::uint32_t>(static_cast<std::uint64_t>(fraction * 4294967296.0 + 0.5)));
}

inline float fl(rts::Fixed value) { return rts::edge::to_float(value); }
inline float fl(rts::Amount value) { return rts::edge::to_float(value); }
inline float fl(mow::sim::Angle value) { return rts::edge::radians(value); }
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
