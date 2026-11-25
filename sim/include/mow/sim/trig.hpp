#pragma once
// Deterministic trigonometry from lookup tables. No libm.
//
// An Angle is a 32-bit binary angle: 2^32 is one full turn, so addition wraps
// around exactly as a heading should and there is no degrees/radians choice to
// get wrong. sin and cos return Fixed in [-1, 1].
#include <compare>
#include <cstdint>

#include "mow/sim/fixed.hpp"

namespace mow::sim {

struct Angle {
    std::uint32_t turn32 = 0;

    static constexpr Angle from_raw(std::uint32_t v) noexcept { return Angle{v}; }
    static constexpr Angle zero() noexcept { return Angle{0}; }
    static constexpr Angle quarter() noexcept { return Angle{0x40000000u}; }
    static constexpr Angle half() noexcept { return Angle{0x80000000u}; }
    // numerator / denominator of a full turn, e.g. from_turn_fraction(1, 8) is 45 degrees.
    static constexpr Angle from_turn_fraction(std::uint32_t numerator, std::uint32_t denominator) noexcept {
        return Angle{static_cast<std::uint32_t>((static_cast<std::uint64_t>(numerator) << 32) / denominator)};
    }
    friend constexpr Angle operator+(Angle a, Angle b) noexcept { return Angle{a.turn32 + b.turn32}; }
    friend constexpr Angle operator-(Angle a, Angle b) noexcept { return Angle{a.turn32 - b.turn32}; }
    constexpr auto operator<=>(const Angle&) const noexcept = default;
};

Fixed sin(Angle a) noexcept;
Fixed cos(Angle a) noexcept;
// Angle of the vector (x, y) measured counterclockwise from +x. atan2(0, 0) is zero.
Angle atan2(Fixed y, Fixed x) noexcept;

}  // namespace mow::sim
