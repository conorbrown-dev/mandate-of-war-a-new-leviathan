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
