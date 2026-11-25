#include <cmath>
#include <cstdint>

#include "mini_test.hpp"
#include "mow/sim/fixed.hpp"
#include "mow/sim/rng.hpp"
#include "mow/sim/trig.hpp"
#include "mow/sim/trig_tables.hpp"

using mow::sim::Angle;
using mow::sim::Fixed;

namespace {
constexpr double kTwoPi = 6.283185307179586476925286766559;
double to_double(Fixed v) { return static_cast<double>(v.raw()) / 65536.0; }
double turns_of(Angle a) { return static_cast<double>(a.turn32) / 4294967296.0; }
}  // namespace

MOW_TEST(trig_exact_cardinal_points) {
    MOW_CHECK(mow::sim::sin(Angle::zero()) == Fixed::zero());
    MOW_CHECK(mow::sim::sin(Angle::quarter()) == Fixed::one());
    MOW_CHECK(mow::sim::sin(Angle::half()) == Fixed::zero());
    MOW_CHECK(mow::sim::sin(Angle::half() + Angle::quarter()) == -Fixed::one());
    MOW_CHECK(mow::sim::cos(Angle::zero()) == Fixed::one());
    MOW_CHECK(mow::sim::cos(Angle::quarter()) == Fixed::zero());
    MOW_CHECK(mow::sim::cos(Angle::half()) == -Fixed::one());
    MOW_CHECK(Angle::from_turn_fraction(1, 8).turn32 == 0x20000000u);
    MOW_CHECK((Angle::half() + Angle::half()).turn32 == 0u);  // wraps exactly
}

MOW_TEST(trig_tables_have_expected_endpoints_and_are_monotone) {
    using namespace mow::sim::detail;
    MOW_CHECK(sin_quarter_q30[0] == 0);
    MOW_CHECK(sin_quarter_q30[kTableSegments] == (1 << 30));
    MOW_CHECK(sin_quarter_q30[kTableSegments + 1] == sin_quarter_q30[kTableSegments]);
    MOW_CHECK(atan_ratio_turn32[0] == 0u);
    MOW_CHECK(atan_ratio_turn32[kTableSegments] == (1u << 29));  // atan(1) is an eighth of a turn
    bool monotone = true;
    for (int i = 0; i < kTableSegments; ++i) {
        if (sin_quarter_q30[i + 1] < sin_quarter_q30[i]) monotone = false;
        if (atan_ratio_turn32[i + 1] < atan_ratio_turn32[i]) monotone = false;
    }
    MOW_CHECK(monotone);
}

MOW_TEST(trig_sin_cos_match_libm_within_one_raw_unit) {
    double worst = 0.0;
    for (std::uint64_t step = 0; step < 100000; ++step) {
        const Angle a = Angle::from_raw(static_cast<std::uint32_t>(step * 42951u));  // sweeps the full circle
        const double radians = turns_of(a) * kTwoPi;
        const double es = std::fabs(to_double(mow::sim::sin(a)) - std::sin(radians));
        const double ec = std::fabs(to_double(mow::sim::cos(a)) - std::cos(radians));
        if (es > worst) worst = es;
        if (ec > worst) worst = ec;
    }
    MOW_CHECK(worst * 65536.0 <= 1.0);
}

MOW_TEST(trig_sin_is_odd_and_pythagorean_identity_holds) {
    mow::sim::Pcg32 rng(1, 2);
    for (int i = 0; i < 5000; ++i) {
        const Angle a = Angle::from_raw(rng.next());
        const Angle negated = Angle::zero() - a;
        MOW_CHECK(mow::sim::sin(negated) == -mow::sim::sin(a));
        const Fixed s = mow::sim::sin(a), c = mow::sim::cos(a);
        const Fixed one = s * s + c * c;
        MOW_CHECK(mow::sim::abs(one - Fixed::one()).raw() <= 4);
    }
}

MOW_TEST(trig_atan2_exact_axes_and_diagonals) {
    const Fixed one = Fixed::one();
    const Fixed zero = Fixed::zero();
    MOW_CHECK(mow::sim::atan2(zero, zero) == Angle::zero());
    MOW_CHECK(mow::sim::atan2(zero, one) == Angle::zero());
    MOW_CHECK(mow::sim::atan2(one, zero) == Angle::quarter());
    MOW_CHECK(mow::sim::atan2(zero, -one) == Angle::half());
    MOW_CHECK(mow::sim::atan2(-one, zero).turn32 == 0xC0000000u);
    MOW_CHECK(mow::sim::atan2(one, one).turn32 == 0x20000000u);
    MOW_CHECK(mow::sim::atan2(one, -one).turn32 == 0x60000000u);
    MOW_CHECK(mow::sim::atan2(-one, -one).turn32 == 0xA0000000u);
    MOW_CHECK(mow::sim::atan2(-one, one).turn32 == 0xE0000000u);
}

MOW_TEST(trig_atan2_matches_libm_over_a_grid) {
    std::int64_t worst = 0;
    for (int yi = -40; yi <= 40; ++yi) {
        for (int xi = -40; xi <= 40; ++xi) {
            if (xi == 0 && yi == 0) continue;
            const Angle got = mow::sim::atan2(Fixed::from_int(yi * 7), Fixed::from_int(xi * 5));
            double expected_turns = std::atan2(static_cast<double>(yi * 7), static_cast<double>(xi * 5)) / kTwoPi;
            if (expected_turns < 0) expected_turns += 1.0;
            const std::uint32_t expected = static_cast<std::uint32_t>(std::llround(expected_turns * 4294967296.0));
            const std::int32_t diff = static_cast<std::int32_t>(got.turn32 - expected);  // wrapped difference
            const std::int64_t magnitude = diff < 0 ? -static_cast<std::int64_t>(diff) : static_cast<std::int64_t>(diff);
            if (magnitude > worst) worst = magnitude;
        }
    }
    MOW_CHECK(worst < 1000);  // under 2.4e-7 of a turn (about 0.00009 degrees)
}

MOW_TEST(trig_atan2_inverts_sin_cos) {
    mow::sim::Pcg32 rng(5, 6);
    for (int i = 0; i < 3000; ++i) {
        const Angle a = Angle::from_raw(rng.next());
        const Fixed radius = Fixed::from_int(1000);
        const Angle back = mow::sim::atan2(radius * mow::sim::sin(a), radius * mow::sim::cos(a));
        const std::int32_t diff = static_cast<std::int32_t>(back.turn32 - a.turn32);
        const std::int64_t magnitude = diff < 0 ? -static_cast<std::int64_t>(diff) : static_cast<std::int64_t>(diff);
        MOW_CHECK(magnitude < 43000);  // 1e-5 of a turn
    }
}
