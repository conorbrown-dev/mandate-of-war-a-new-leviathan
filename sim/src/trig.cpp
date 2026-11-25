#include "mow/sim/trig.hpp"

#include "mow/sim/trig_tables.hpp"

namespace mow::sim {

namespace {

constexpr std::uint32_t kQuarter = 0x40000000u;
constexpr std::uint32_t kHalf = 0x80000000u;
constexpr int kIndexShift = 20;  // 2^30 range / 1024 segments
constexpr std::uint32_t kFractionMask = (1u << kIndexShift) - 1u;

}  // namespace

Fixed sin(Angle a) noexcept {
    const bool negative = a.turn32 >= kHalf;
    const std::uint32_t within_half = a.turn32 & (kHalf - 1u);
    const std::uint32_t reflected = within_half <= kQuarter ? within_half : kHalf - within_half;  // [0, 2^30]
    const std::uint32_t index = reflected >> kIndexShift;
    const std::int64_t fraction = reflected & kFractionMask;
    const std::int64_t t0 = detail::sin_quarter_q30[index];
    const std::int64_t t1 = detail::sin_quarter_q30[index + 1];
    const std::int64_t q30 = t0 + (((t1 - t0) * fraction + (std::int64_t{1} << (kIndexShift - 1))) >> kIndexShift);
    const std::int64_t raw = (q30 + (std::int64_t{1} << 13)) >> 14;  // Q30 -> Q16, rounded
    return Fixed::from_raw(negative ? -raw : raw);
}

Fixed cos(Angle a) noexcept { return sin(a + Angle::quarter()); }

Angle atan2(Fixed y, Fixed x) noexcept {
    const std::int64_t ry = y.raw();
    const std::int64_t rx = x.raw();
    if (ry == 0 && rx == 0) return Angle::zero();
    const std::uint64_t ay = ry < 0 ? static_cast<std::uint64_t>(0) - static_cast<std::uint64_t>(ry) : static_cast<std::uint64_t>(ry);
    const std::uint64_t ax = rx < 0 ? static_cast<std::uint64_t>(0) - static_cast<std::uint64_t>(rx) : static_cast<std::uint64_t>(rx);
    const bool steep = ay > ax;
    std::uint64_t numerator = steep ? ax : ay;
    std::uint64_t denominator = steep ? ay : ax;  // > 0 because the vector is not zero
    while (denominator >= (std::uint64_t{1} << 32)) {
        denominator >>= 1;
        numerator >>= 1;
    }
    const std::uint64_t ratio_q30 = (numerator << 30) / denominator;  // [0, 2^30]
    const std::uint32_t index = static_cast<std::uint32_t>(ratio_q30 >> kIndexShift);
    const std::uint64_t fraction = ratio_q30 & kFractionMask;
    const std::uint64_t a0 = detail::atan_ratio_turn32[index];
    const std::uint64_t a1 = detail::atan_ratio_turn32[index + 1];
    const std::uint32_t base = static_cast<std::uint32_t>(a0 + (((a1 - a0) * fraction + (std::uint64_t{1} << (kIndexShift - 1))) >> kIndexShift));
    const std::uint32_t theta = steep ? kQuarter - base : base;  // angle within the first quadrant
    if (rx >= 0) return Angle{ry >= 0 ? theta : static_cast<std::uint32_t>(0) - theta};
    return Angle{ry >= 0 ? kHalf - theta : kHalf + theta};
}

}  // namespace mow::sim
