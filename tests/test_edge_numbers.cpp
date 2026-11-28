// The host edge (src/edge/numbers.hpp): the floats a view is given, the whole numbers a host's
// figure becomes, and no value at all for a number that cannot be one.

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>

#include "edge/numbers.hpp"
#include "fx.hpp"
#include "mow/sim/rng.hpp"
#include "test_framework.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }
bool same_bits(float a, float b) { return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b); }
}  // namespace

TEST(the_host_edge_shows_a_view_the_nearest_floats) {
    mow::sim::Pcg32 rng(24, 0);
    for (int i = 0; i < 100000; ++i) {
        const std::uint64_t bits = (static_cast<std::uint64_t>(rng.next()) << 32) | rng.next();
        // Every size of value, not only the huge ones.
        const auto raw = static_cast<std::int64_t>(bits) >> (i % 60);
        const auto angle = mow::sim::Angle::from_raw(static_cast<std::uint32_t>(bits));
        // The nearest float to the raw count, scaled by a power of two, which rounds nothing.
        check(same_bits(edge::to_float(Fixed::from_raw(raw)), std::ldexp(static_cast<float>(raw), -16)), "a Fixed");
        check(same_bits(edge::to_float(Amount::from_raw(raw)), static_cast<float>(static_cast<double>(raw) / 1.0e6)),
              "an Amount");
        const double turns = static_cast<double>(static_cast<std::int32_t>(angle.turn32)) / 4294967296.0;
        check(angle == mow::sim::Angle::half() ||
                  std::abs(static_cast<double>(edge::radians(angle)) - turns * 6.283185307179586) < 3.0e-7,
              "a heading");
    }
    check(same_bits(edge::radians(mow::sim::Angle::half()), 3.14159265f), "a half turn is plus pi");
    check(edge::to_float(Fixed::from_int(-3)) == -3.0f && edge::to_float(Amount::from_ratio(5, 2)) == 2.5f,
          "plain values");
}

TEST(the_host_edge_takes_a_float_to_the_nearest_step_halves_away_from_zero) {
    mow::sim::Pcg32 rng(24, 1);
    for (int i = 0; i < 100000; ++i) {
        const float value = (static_cast<float>(rng.bounded(80000001)) - 40000000.0f) / static_cast<float>(1 + i % 997);
        const auto fixed = edge::fixed_from(value);
        const auto amount = edge::amount_from(value);
        // (llround takes halves away from zero too.)
        check(fixed && fixed->raw() == std::llround(static_cast<double>(value) * 65536.0), "a Fixed from a float");
        check(amount && amount->raw() == std::llround(static_cast<double>(value) * 1.0e6), "an Amount from a float");
        check(edge::clamped_fixed(value) == *fixed && edge::clamped_amount(value) == *amount,
              "the unrefusing forms give the same figure");
    }
    check(edge::amount_from(77.6)->raw() == 77600000 && edge::clamped_amount_from_data(77.6).raw() == 77600000,
          "a decimal keeps its digits");
    check(edge::clamped_amount(77.6f).raw() == 77599998, "a single has already lost them");
    check(edge::fixed_from(2.2)->raw() == 144179, "2.2");
    check(edge::fixed_from(1.0 / 131072.0)->raw() == 1 && edge::fixed_from(-1.0 / 131072.0)->raw() == -1,
          "halves go away from zero");
    check(edge::amount_from(0.0000005)->raw() == 1 && edge::amount_from(-0.0000005)->raw() == -1, "for amounts too");
}

TEST(the_unrefusing_forms_stop_at_the_ends_and_take_no_number_as_zero) {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float infinity = std::numeric_limits<float>::infinity();
    for (const float huge : {infinity, 1.0e30f}) {
        check(edge::clamped_fixed(huge) == Fixed::max() && edge::clamped_fixed(-huge) == Fixed::min(), "a Fixed");
        check(edge::clamped_fixed_floor(huge) == Fixed::max() && edge::clamped_fixed_floor(-huge) == Fixed::min(),
              "rounded down");
        check(edge::clamped_fixed_ceil(huge) == Fixed::max() && edge::clamped_fixed_ceil(-huge) == Fixed::min(),
              "rounded up");
        check(edge::clamped_amount(huge) == Amount::max() && edge::clamped_amount(-huge) == Amount::min(), "an Amount");
        check(edge::clamped_amount_from_data(huge) == Amount::max() &&
                  edge::clamped_amount_from_data(-huge) == Amount::min(), "an Amount from a decimal");
    }
    check(edge::clamped_fixed(nan) == Fixed::zero() && edge::clamped_fixed_floor(nan) == Fixed::zero() &&
              edge::clamped_fixed_ceil(nan) == Fixed::zero() && edge::clamped_amount(nan) == Amount::zero() &&
              edge::clamped_amount_from_data(nan) == Amount::zero(), "no number is zero");
    // A test's place for the grids is off every map when it is no number, never the middle of it.
    check(fx_floor(nan) == Fixed::max() && fx_floor(-0.00001f).raw() == -1, "a grid is asked about no place");
}

TEST(the_host_edge_refuses_numbers_that_cannot_be_orders) {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double infinity = std::numeric_limits<double>::infinity();
    for (const double bad : {nan, -nan, infinity, -infinity, 1.0e300, -1.0e300, 9.0e18, -9.0e18}) {
        check(!edge::fixed_from(bad).has_value(), "no Fixed");
        check(!edge::amount_from(bad).has_value(), "no Amount");
    }
    // The limits are the ends of the 64-bit counts.
    check(edge::fixed_from(1.3e14).has_value() && !edge::fixed_from(1.4e14).has_value(), "the end of Fixed");
    check(edge::amount_from(8.9e12).has_value() && !edge::amount_from(9.1e12).has_value(), "the end of Amount");
    check(edge::fixed_from(-1.3e14).has_value() && !edge::fixed_from(-1.4e14).has_value(), "negative Fixed");
    check(edge::fixed_from(0.0) == Fixed::zero() && edge::fixed_from(-0.0) == Fixed::zero(), "zero is a number");
}

TEST(the_host_edge_rounds_down_and_up) {
    mow::sim::Pcg32 rng(24, 2);
    for (int i = 0; i < 100000; ++i) {
        const float value = (static_cast<float>(rng.bounded(80000001)) - 40000000.0f) / static_cast<float>(1 + i % 997);
        const auto down = edge::fixed_floor_from(value), up = edge::fixed_ceil_from(value);
        const double scaled = static_cast<double>(value) * 65536.0;
        check(down && down->raw() == static_cast<std::int64_t>(std::floor(scaled)), "rounded down");
        check(up && up->raw() == static_cast<std::int64_t>(std::ceil(scaled)), "rounded up");
        check(edge::clamped_fixed_floor(value) == *down && edge::clamped_fixed_ceil(value) == *up,
              "the unrefusing forms give the same figure");
    }
    // A hair below nothing is below it, and a hair above is above.
    check(edge::fixed_floor_from(-1.0e-20)->raw() == -1 && edge::fixed_ceil_from(-1.0e-20)->raw() == 0, "below nothing");
    check(edge::fixed_floor_from(1.0e-20)->raw() == 0 && edge::fixed_ceil_from(1.0e-20)->raw() == 1, "above nothing");
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double infinity = std::numeric_limits<double>::infinity();
    for (const double bad : {nan, infinity, -infinity, 1.0e300, -1.0e300}) {
        check(!edge::fixed_floor_from(bad).has_value() && !edge::fixed_ceil_from(bad).has_value(), "no Fixed");
    }
}
