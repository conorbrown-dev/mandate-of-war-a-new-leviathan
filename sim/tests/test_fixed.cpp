#include <cstdint>
#include <limits>

#include "mini_test.hpp"
#include "mow/sim/amount.hpp"
#include "mow/sim/fixed.hpp"
#include "mow/sim/rng.hpp"

using mow::sim::Fixed;
using mow::sim::Pcg32;

namespace {
Fixed raw(std::int64_t v) { return Fixed::from_raw(v); }
Fixed whole(std::int64_t v) { return Fixed::from_int(v); }

// Exact reference for small operands: round half away from zero of a*b / 2^16.
std::int64_t reference_mul(std::int64_t a, std::int64_t b) {
    const std::int64_t product = a * b;
    const std::int64_t magnitude = product < 0 ? -product : product;
    const std::int64_t rounded = (magnitude + 0x8000) >> 16;
    return product < 0 ? -rounded : rounded;
}
// True when std::numeric_limits<T> can be used at all.
template <typename T>
concept HasNumericLimits = requires { sizeof(std::numeric_limits<T>); };
}  // namespace

// The primary std::numeric_limits answers zero for a type it does not know, so "infinity" as a
// "nothing found yet" distance would silently become 0 when a float turns into Fixed. Using it on
// the number types must not compile: write Fixed::max() or Amount::max().
static_assert(HasNumericLimits<int>);
static_assert(!HasNumericLimits<mow::sim::Fixed>);
static_assert(!HasNumericLimits<mow::sim::Amount>);

MOW_TEST(fixed_basic_construction_and_ordering) {
    MOW_CHECK(whole(3).raw() == 3 * 65536);
    MOW_CHECK(Fixed::one().raw() == 65536);
    MOW_CHECK(Fixed().raw() == 0);
    MOW_CHECK(whole(2) < whole(3));
    MOW_CHECK(whole(-2) < whole(0));
    MOW_CHECK(whole(5) == raw(5 * 65536));
    MOW_CHECK(Fixed::min().raw() == -Fixed::max().raw());
    MOW_CHECK(raw(INT64_MIN) == Fixed::min());  // from_raw never produces the unrepresentable minimum
    MOW_CHECK(whole(INT64_MAX) == Fixed::max());
    MOW_CHECK(whole(INT64_MIN) == Fixed::min());
}

MOW_TEST(fixed_add_sub_neg_saturate_without_overflow) {
    MOW_CHECK(whole(2) + whole(3) == whole(5));
    MOW_CHECK(whole(2) - whole(3) == whole(-1));
    MOW_CHECK(Fixed::max() + Fixed::one() == Fixed::max());
    MOW_CHECK(Fixed::min() - Fixed::one() == Fixed::min());
    MOW_CHECK(Fixed::max() + Fixed::max() == Fixed::max());
    MOW_CHECK(Fixed::min() + Fixed::min() == Fixed::min());
    MOW_CHECK(Fixed::max() - Fixed::min() == Fixed::max());
    MOW_CHECK(-Fixed::max() == Fixed::min());
    MOW_CHECK(-Fixed::min() == Fixed::max());
    MOW_CHECK(raw(Fixed::kMinRaw) + raw(-1) == Fixed::min());
    MOW_CHECK(mow::sim::abs(whole(-4)) == whole(4));
    MOW_CHECK(mow::sim::abs(Fixed::min()) == Fixed::max());
    MOW_CHECK(mow::sim::clamp(whole(9), whole(0), whole(5)) == whole(5));
    MOW_CHECK(mow::sim::min(whole(1), whole(2)) == whole(1));
    MOW_CHECK(mow::sim::max(whole(1), whole(2)) == whole(2));
}

MOW_TEST(fixed_multiply_rounds_half_away_from_zero) {
    MOW_CHECK(whole(3) * whole(4) == whole(12));
    MOW_CHECK(raw(32768) * raw(32768) == raw(16384));  // 0.5 * 0.5 = 0.25
    MOW_CHECK(whole(-3) * whole(4) == whole(-12));
    MOW_CHECK(whole(-3) * whole(-4) == whole(12));
    MOW_CHECK((raw(32768) * raw(1)).raw() == 1);    // exactly 0.5 raw rounds away from zero
    MOW_CHECK((raw(-32768) * raw(1)).raw() == -1);
    MOW_CHECK((raw(32767) * raw(1)).raw() == 0);
    MOW_CHECK((raw(-32767) * raw(1)).raw() == 0);
    MOW_CHECK(whole(0) * Fixed::max() == whole(0));
}

MOW_TEST(fixed_multiply_matches_exact_reference_on_small_operands) {
    Pcg32 rng(7, 11);
    for (int i = 0; i < 20000; ++i) {
        const std::int64_t a = static_cast<std::int64_t>(rng.next() & 0x3FFFFFFu) - 0x2000000;
        const std::int64_t b = static_cast<std::int64_t>(rng.next() & 0x3FFFFFFu) - 0x2000000;
        MOW_CHECK((raw(a) * raw(b)).raw() == reference_mul(a, b));
    }
}

MOW_TEST(fixed_multiply_wide_path_and_saturation) {
    MOW_CHECK(whole(20000) * whole(20000) == whole(400000000));  // a 26 km map squared distance fits
    MOW_CHECK(whole(40000) * whole(3) == whole(120000));          // operand above 2^31 raw: wide path
    MOW_CHECK(whole(-40000) * whole(3) == whole(-120000));
    MOW_CHECK(Fixed::max() * whole(2) == Fixed::max());
    MOW_CHECK(Fixed::min() * whole(2) == Fixed::min());
    MOW_CHECK(Fixed::max() * Fixed::max() == Fixed::max());
    MOW_CHECK(Fixed::min() * Fixed::max() == Fixed::min());
    MOW_CHECK(Fixed::min() * Fixed::min() == Fixed::max());
    MOW_CHECK(whole(1000000000000) * Fixed::one() == whole(1000000000000));
    MOW_CHECK(Fixed::max() * Fixed::one() == Fixed::max());
}

MOW_TEST(mul_u64_matches_known_products) {
    using mow::sim::detail::mul_u64;
    const auto top = mul_u64(UINT64_MAX, UINT64_MAX);
    MOW_CHECK(top.hi == 0xFFFFFFFFFFFFFFFEull && top.lo == 1);
    const auto carry = mul_u64(std::uint64_t{1} << 32, std::uint64_t{1} << 32);
    MOW_CHECK(carry.hi == 1 && carry.lo == 0);
    Pcg32 rng(3, 5);
    for (int i = 0; i < 2000; ++i) {
        const std::uint64_t a = (static_cast<std::uint64_t>(rng.next()) << 32) | rng.next();
        const std::uint64_t b = (static_cast<std::uint64_t>(rng.next()) << 32) | rng.next();
        MOW_CHECK(mul_u64(a, b).lo == a * b);  // low half must equal the wrapping product
        MOW_CHECK(mul_u64(a, b).hi == mul_u64(b, a).hi);
    }
}

MOW_TEST(fixed_divide_rounds_and_handles_zero) {
    MOW_CHECK(whole(12) / whole(4) == whole(3));
    MOW_CHECK(whole(7) / whole(2) == raw(3 * 65536 + 32768));
    MOW_CHECK(whole(-7) / whole(2) == raw(-(3 * 65536 + 32768)));
    MOW_CHECK(whole(7) / whole(-2) == raw(-(3 * 65536 + 32768)));
    MOW_CHECK((whole(1) / whole(3)).raw() == 21845);   // 21845.33 rounds down
    MOW_CHECK((whole(2) / whole(3)).raw() == 43691);   // 43690.67 rounds up
    MOW_CHECK((whole(-2) / whole(3)).raw() == -43691);
    MOW_CHECK(whole(5) / whole(0) == Fixed::max());
    MOW_CHECK(whole(-5) / whole(0) == Fixed::min());
    MOW_CHECK(whole(0) / whole(0) == whole(0));
    MOW_CHECK(Fixed::max() / raw(1) == Fixed::max());
    MOW_CHECK(Fixed::min() / raw(1) == Fixed::min());
    MOW_CHECK(whole(10000000000) / whole(5) == whole(2000000000));  // numerator above 2^47 raw: wide path
    MOW_CHECK(whole(-10000000000) / whole(5) == whole(-2000000000));
    MOW_CHECK(Fixed::max() / Fixed::max() == Fixed::one());
}

MOW_TEST(fixed_from_ratio) {
    MOW_CHECK(Fixed::from_ratio(1, 3).raw() == 21845);
    MOW_CHECK(Fixed::from_ratio(-1, 3).raw() == -21845);
    MOW_CHECK(Fixed::from_ratio(2, 3).raw() == 43691);
    MOW_CHECK(Fixed::from_ratio(7, 2) == raw(3 * 65536 + 32768));
    MOW_CHECK(Fixed::from_ratio(9, 0) == Fixed::max());
    MOW_CHECK(Fixed::from_ratio(INT64_MIN, 1) == Fixed::min());
}

MOW_TEST(fixed_floor_and_round_to_integers) {
    MOW_CHECK(raw(-1).floor_int() == -1);
    MOW_CHECK(raw(-65536).floor_int() == -1);
    MOW_CHECK(raw(-65537).floor_int() == -2);
    MOW_CHECK(raw(65535).floor_int() == 0);
    MOW_CHECK(Fixed::min().floor_int() < 0);  // no overflow at the extreme
    MOW_CHECK(raw(2 * 65536 + 32768).round_int() == 3);
    MOW_CHECK(raw(-(2 * 65536 + 32768)).round_int() == -3);
    MOW_CHECK(raw(2 * 65536 + 32767).round_int() == 2);
    MOW_CHECK(raw(-(2 * 65536 + 32767)).round_int() == -2);
}

MOW_TEST(integer_square_root_is_exact_floor) {
    using mow::sim::isqrt_u64;
    MOW_CHECK(isqrt_u64(0) == 0);
    MOW_CHECK(isqrt_u64(1) == 1);
    MOW_CHECK(isqrt_u64(3) == 1);
    MOW_CHECK(isqrt_u64(4) == 2);
    MOW_CHECK(isqrt_u64(15) == 3);
    MOW_CHECK(isqrt_u64(16) == 4);
    MOW_CHECK(isqrt_u64(UINT64_MAX) == 4294967295ull);
    Pcg32 rng(9, 9);
    for (int i = 0; i < 5000; ++i) {
        const std::uint64_t n = (static_cast<std::uint64_t>(rng.next()) << 32) | rng.next();
        const std::uint64_t r = isqrt_u64(n);
        const auto lower = mow::sim::detail::mul_u64(r, r);
        const auto upper = mow::sim::detail::mul_u64(r + 1, r + 1);
        MOW_CHECK(lower.hi == 0 && lower.lo <= n);                      // r*r <= n
        MOW_CHECK(upper.hi != 0 || upper.lo > n);                       // (r+1)^2 > n
    }
}

MOW_TEST(fixed_sqrt_and_length) {
    using mow::sim::sqrt;
    MOW_CHECK(sqrt(whole(4)) == whole(2));
    MOW_CHECK(sqrt(whole(0)) == whole(0));
    MOW_CHECK(sqrt(whole(-9)) == whole(0));
    MOW_CHECK(sqrt(whole(2)).raw() == 92681);  // floor(sqrt(2) * 65536)
    MOW_CHECK(sqrt(whole(1000000000000)) == whole(1000000));  // above 2^48 raw
    MOW_CHECK(sqrt(Fixed::max()) > whole(1000000));
    MOW_CHECK(mow::sim::length(whole(3), whole(4)) == whole(5));
    MOW_CHECK(mow::sim::length(whole(-3), whole(-4)) == whole(5));
    MOW_CHECK(mow::sim::length_squared(whole(3), whole(4)) == whole(25));
    MOW_CHECK(mow::sim::length(whole(20000), whole(20000)) > whole(28284));
}

using mow::sim::fixed_ratio;
using mow::sim::mul_div;

// fixed_ratio is a constant: these are checked by the compiler.
static_assert(fixed_ratio(11, 5).raw() == 144179);     // 2.2
static_assert(fixed_ratio(2, 3).raw() == 43691);
static_assert(fixed_ratio(-1, 3).raw() == -21845);
static_assert(fixed_ratio(1, -3).raw() == -21845);
static_assert(fixed_ratio(-1, -3).raw() == 21845);
static_assert(fixed_ratio(776, 10).raw() == 5085594);  // 77.6
static_assert(fixed_ratio(1, 2).raw() == 32768);
static_assert(fixed_ratio(1, 131072).raw() == 1);      // half of 1/65536: away from zero
static_assert(fixed_ratio(-1, 131072).raw() == -1);
static_assert(fixed_ratio(40000, 1) == Fixed::from_int(40000));
static_assert(fixed_ratio(0, 7) == Fixed::zero());

MOW_TEST(fixed_ratio_rounds_as_from_ratio_does) {
    // A constexpr table, as a rules table would be written.
    constexpr Fixed table[] = {fixed_ratio(1, 20), fixed_ratio(22, 10), fixed_ratio(-35, 100), fixed_ratio(1, 300),
                               fixed_ratio(299792458, 1000), fixed_ratio(-123456789, 10007), fixed_ratio(1, 1000000)};
    const std::int64_t pairs[][2] = {{1, 20}, {22, 10}, {-35, 100}, {1, 300}, {299792458, 1000}, {-123456789, 10007},
                                     {1, 1000000}};
    for (std::size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i) {
        MOW_CHECK(table[i] == Fixed::from_ratio(pairs[i][0], pairs[i][1]));
    }
}

MOW_TEST(mul_div_divides_the_whole_product_once) {
    MOW_CHECK(mul_div(whole(10), 1, 3).raw() == 218453);
    MOW_CHECK(mul_div(whole(10), 2, 3).raw() == 436907);
    MOW_CHECK(mul_div(whole(10), 3, 3) == whole(10));
    // Halves go away from zero, for every sign.
    MOW_CHECK(mul_div(raw(1), 1, 2) == raw(1));
    MOW_CHECK(mul_div(raw(-1), 1, 2) == raw(-1));
    MOW_CHECK(mul_div(raw(1), -1, 2) == raw(-1));
    MOW_CHECK(mul_div(raw(1), 1, -2) == raw(-1));
    MOW_CHECK(mul_div(raw(-1), -1, 2) == raw(1));
    // 40 km times 999999 / 1000000 loses 2621 raw (4 cm) if the quotient is a Fixed first.
    MOW_CHECK(mul_div(whole(40000), 999999, 1000000).raw() == 2621437379);
    MOW_CHECK((whole(40000) * Fixed::from_ratio(999999, 1000000)).raw() == 2621440000);
    // A product past 64 bits is still exact.
    MOW_CHECK(mul_div(raw(std::int64_t{1} << 40), std::int64_t{1} << 40, std::int64_t{1} << 41) == raw(std::int64_t{1} << 39));
    MOW_CHECK(mul_div(Fixed::max(), INT64_MAX, INT64_MAX) == Fixed::max());
    MOW_CHECK(mul_div(Fixed::max(), INT64_MAX - 1, INT64_MAX) == raw(INT64_MAX - 1));
    MOW_CHECK(mul_div(Fixed::min(), INT64_MIN, INT64_MIN) == Fixed::min());
    // Saturation and a zero divisor.
    MOW_CHECK(mul_div(Fixed::max(), 2, 1) == Fixed::max());
    MOW_CHECK(mul_div(Fixed::max(), -2, 1) == Fixed::min());
    MOW_CHECK(mul_div(whole(5), 3, 0) == Fixed::max());
    MOW_CHECK(mul_div(whole(-5), 3, 0) == Fixed::min());
    MOW_CHECK(mul_div(whole(5), -3, 0) == Fixed::min());
    MOW_CHECK(mul_div(whole(0), 3, 0) == Fixed::zero());
    MOW_CHECK(mul_div(whole(5), 0, 0) == Fixed::zero());
}

MOW_TEST(muldiv_u64_handles_divisors_that_use_every_bit) {
    using mow::sim::detail::muldiv_u64;
    const std::uint64_t big = UINT64_MAX - 2;
    MOW_CHECK(muldiv_u64(big - 1, big, big) == big - 1);
    MOW_CHECK(muldiv_u64(big, big - 1, big) == big - 1);
    MOW_CHECK(muldiv_u64(UINT64_MAX, UINT64_MAX, UINT64_MAX) == UINT64_MAX);
    MOW_CHECK(muldiv_u64(UINT64_MAX, 2, 1) == UINT64_MAX);   // does not fit
    MOW_CHECK(muldiv_u64(7, 1, 2) == 4);
    // (2^63 + 1) * 3 / (2^63 + 3) is just under 3.
    MOW_CHECK(muldiv_u64((std::uint64_t{1} << 63) + 1, 3, (std::uint64_t{1} << 63) + 3) == 3);
}
