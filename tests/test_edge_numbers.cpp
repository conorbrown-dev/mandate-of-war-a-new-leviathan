// The host edge (src/edge/numbers.hpp): the same floats the simulation's own conversions give, and
// no value at all for a number that cannot be one.

#include <bit>
#include <cstdint>
#include <limits>
#include <stdexcept>

#include "edge/numbers.hpp"
#include "mow/sim/rng.hpp"
#include "simulation/coord.hpp"
#include "test_framework.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }
bool same_bits(float a, float b) { return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b); }
}  // namespace

TEST(the_host_edge_gives_the_same_floats_as_to_coord_and_to_radians) {
    mow::sim::Pcg32 rng(24, 0);
    for (int i = 0; i < 100000; ++i) {
        const std::uint64_t bits = (static_cast<std::uint64_t>(rng.next()) << 32) | rng.next();
        // Every size of value, not only the huge ones.
        const auto raw = static_cast<std::int64_t>(bits) >> (i % 60);
        const Fixed fixed = Fixed::from_raw(raw);
        const Amount amount = Amount::from_raw(raw);
        const auto angle = mow::sim::Angle::from_raw(static_cast<std::uint32_t>(bits));
        check(same_bits(edge::to_float(fixed), to_coord(fixed)), "a Fixed");
        check(same_bits(edge::to_float(amount), to_coord(amount)), "an Amount");
        check(same_bits(edge::radians(angle), to_radians(angle)), "a heading");
    }
    check(same_bits(edge::radians(mow::sim::Angle::half()), to_radians(mow::sim::Angle::half())) &&
              edge::radians(mow::sim::Angle::half()) > 3.14f,
          "a half turn is plus pi");
    check(edge::to_float(Fixed::from_int(-3)) == -3.0f && edge::to_float(Amount::from_ratio(5, 2)) == 2.5f,
          "plain values");
}

TEST(the_host_edge_takes_a_float_as_to_fixed_and_to_amount_do) {
    mow::sim::Pcg32 rng(24, 1);
    for (int i = 0; i < 100000; ++i) {
        const float value = (static_cast<float>(rng.bounded(80000001)) - 40000000.0f) / static_cast<float>(1 + i % 997);
        const auto fixed = edge::fixed_from(value);
        const auto amount = edge::amount_from(value);
        check(fixed && *fixed == to_fixed(value), "a Fixed from a float");
        check(amount && *amount == to_amount(value), "an Amount from a float");
    }
    check(edge::amount_from(77.6) == amount_from_data(77.6) && edge::amount_from(77.6)->raw() == 77600000,
          "a decimal keeps its digits");
    check(edge::fixed_from(2.2)->raw() == 144179, "2.2");
    check(edge::fixed_from(1.0 / 131072.0)->raw() == 1 && edge::fixed_from(-1.0 / 131072.0)->raw() == -1,
          "halves go away from zero");
    check(edge::amount_from(0.0000005)->raw() == 1 && edge::amount_from(-0.0000005)->raw() == -1, "for amounts too");
}

TEST(the_host_edge_refuses_numbers_that_cannot_be_orders) {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double infinity = std::numeric_limits<double>::infinity();
    for (const double bad : {nan, -nan, infinity, -infinity, 1.0e300, -1.0e300, 9.0e18, -9.0e18}) {
        check(!edge::fixed_from(bad).has_value(), "no Fixed");
        check(!edge::amount_from(bad).has_value(), "no Amount");
    }
    // The limits are those where to_fixed and to_amount would saturate.
    check(edge::fixed_from(1.3e14).has_value() && !edge::fixed_from(1.4e14).has_value(), "the end of Fixed");
    check(edge::amount_from(8.9e12).has_value() && !edge::amount_from(9.1e12).has_value(), "the end of Amount");
    check(edge::fixed_from(-1.3e14).has_value() && !edge::fixed_from(-1.4e14).has_value(), "negative Fixed");
    check(edge::fixed_from(0.0) == Fixed::zero() && edge::fixed_from(-0.0) == Fixed::zero(), "zero is a number");
}

TEST(the_host_edge_rounds_down_and_up_as_to_fixed_floor_and_ceil_do) {
    mow::sim::Pcg32 rng(24, 2);
    for (int i = 0; i < 100000; ++i) {
        const float value = (static_cast<float>(rng.bounded(80000001)) - 40000000.0f) / static_cast<float>(1 + i % 997);
        const auto down = edge::fixed_floor_from(value), up = edge::fixed_ceil_from(value);
        check(down && *down == to_fixed_floor(value), "rounded down");
        check(up && *up == to_fixed_ceil(value), "rounded up");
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
