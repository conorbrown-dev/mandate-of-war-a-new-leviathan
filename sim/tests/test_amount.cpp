#include <cstdint>

#include "mini_test.hpp"
#include "mow/sim/amount.hpp"
#include "mow/sim/bytes.hpp"
#include "mow/sim/rng.hpp"

// A decimal where a whole number belongs must not compile: it would be cut to a whole one, and
// Amount times 0.25 would silently be nothing.
template <class T>
concept TimesBy = requires(mow::sim::Amount a, T t) { a * t; };
template <class T>
concept MadeFrom = requires(T t) { mow::sim::Amount::from_int(t); };
template <class T>
concept RatioOf = requires(T t) { mow::sim::Amount::from_ratio(t, 10); };
static_assert(RatioOf<int> && RatioOf<std::int64_t> && !RatioOf<float> && !RatioOf<double>);
static_assert(TimesBy<int> && TimesBy<std::uint32_t> && TimesBy<std::int64_t>);
static_assert(!TimesBy<float> && !TimesBy<double>);
static_assert(MadeFrom<int> && MadeFrom<std::uint32_t> && !MadeFrom<float> && !MadeFrom<double>);

using mow::sim::Amount;
using mow::sim::Fixed;
using mow::sim::Pcg32;

namespace {
Amount millionths(std::int64_t v) { return Amount::from_raw(v); }
Amount units(std::int64_t v) { return Amount::from_int(v); }
Amount decimal(std::int64_t num, std::int64_t den) { return Amount::from_ratio(num, den); }

// A signed value of up to `bits` bits.
std::int64_t draw(Pcg32& rng, int bits) {
    const std::uint64_t wide = (static_cast<std::uint64_t>(rng.next()) << 32) | rng.next();
    const std::int64_t v = static_cast<std::int64_t>(wide >> (64 - bits));
    return (rng.next() & 1u) != 0 ? -v : v;
}

// Exact reference for small operands: a * b / den, halves away from zero.
std::int64_t reference(std::int64_t a, std::int64_t b, std::int64_t den) {
    const std::int64_t product = a * b;
    const std::int64_t magnitude = product < 0 ? -product : product;
    const std::int64_t rounded = (magnitude + den / 2) / den;
    return product < 0 ? -rounded : rounded;
}
}  // namespace

MOW_TEST(amount_holds_decimals_exactly) {
    MOW_CHECK(units(3).raw() == 3000000);
    MOW_CHECK(Amount().raw() == 0);
    MOW_CHECK(decimal(1, 1000).raw() == 1000);
    MOW_CHECK(decimal(776, 10).raw() == 77600000);
    MOW_CHECK(decimal(-15, 1000).raw() == -15000);
    Amount store = units(5000);
    for (int i = 0; i < 1000; ++i) store -= decimal(1, 1000);
    MOW_CHECK(store == units(4999));
    // Three hits of 77.6 take exactly 232.8: nothing is left over to survive on.
    Amount health = decimal(2328, 10);
    for (int hit = 0; hit < 3; ++hit) health -= decimal(776, 10);
    MOW_CHECK(health == Amount::zero());
    // A small charge is never lost, however full the store: the fault floating point had.
    Amount full = units(9000);
    full -= decimal(425, 1000000);
    MOW_CHECK(full.raw() == 9000000000 - 425);
    MOW_CHECK(units(2) < units(3) && units(-2) < Amount::zero() && Amount::min().raw() == -Amount::max().raw());
}

MOW_TEST(amount_arithmetic_saturates_without_overflow) {
    MOW_CHECK(units(2) + units(3) == units(5) && units(2) - units(3) == units(-1));
    MOW_CHECK(millionths(INT64_MIN) == Amount::min());
    MOW_CHECK(units(INT64_MAX) == Amount::max() && units(INT64_MIN) == Amount::min());
    MOW_CHECK(Amount::max() + Amount::one() == Amount::max());
    MOW_CHECK(Amount::min() - Amount::one() == Amount::min());
    MOW_CHECK(Amount::max() - Amount::min() == Amount::max());
    MOW_CHECK(-Amount::min() == Amount::max() && mow::sim::abs(Amount::min()) == Amount::max());
    MOW_CHECK(units(260) * 5 == units(1300) && units(260) * -2 == units(-520) && units(7) * 0 == Amount::zero());
    MOW_CHECK(Amount::max() * 2 == Amount::max() && Amount::max() * -2 == Amount::min());
    MOW_CHECK(Amount::min() * INT64_MIN == Amount::max());
    MOW_CHECK(decimal(1, 0) == Amount::max() && decimal(-1, 0) == Amount::min() && decimal(0, 0) == Amount::zero());
    MOW_CHECK(decimal(INT64_MAX, 1) == Amount::max() && decimal(INT64_MIN, 1) == Amount::min());
    MOW_CHECK(decimal(INT64_MAX, INT64_MAX) == Amount::one() && decimal(INT64_MIN, INT64_MIN) == Amount::one());
    MOW_CHECK(mow::sim::clamp(units(9), units(0), units(5)) == units(5));
    MOW_CHECK(mow::sim::min(units(1), units(2)) == units(1) && mow::sim::max(units(1), units(2)) == units(2));
}

MOW_TEST(amount_rounds_whole_units_both_ways) {
    MOW_CHECK(decimal(25, 10).floor_int() == 2 && decimal(-25, 10).floor_int() == -3 && units(-3).floor_int() == -3);
    MOW_CHECK(decimal(25, 10).round_int() == 3 && decimal(-25, 10).round_int() == -3);
    MOW_CHECK(millionths(2499999).round_int() == 2 && millionths(-2499999).round_int() == -2);
    MOW_CHECK(Amount::max().round_int() == 9223372036855 && Amount::min().floor_int() == -9223372036855);
}

MOW_TEST(amount_times_a_distance_matches_the_exact_answer) {
    // A burn of a few thousandths a metre over part of a metre, and anything else small enough
    // to check in plain integers.
    MOW_CHECK(mow::sim::times(decimal(5, 1000), Fixed::from_ratio(1, 2)) == millionths(2500));
    MOW_CHECK(mow::sim::times(millionths(1), Fixed::from_ratio(1, 2)) == millionths(1));    // half rounds away from zero
    MOW_CHECK(mow::sim::times(millionths(-1), Fixed::from_ratio(1, 2)) == millionths(-1));
    Pcg32 rng(31, 1);
    for (int i = 0; i < 20000; ++i) {
        const std::int64_t a = draw(rng, 30), f = draw(rng, 30);
        MOW_CHECK(mow::sim::times(millionths(a), Fixed::from_raw(f)).raw() == reference(a, f, 65536));
        const std::int64_t num = draw(rng, 40), den = draw(rng, 20);
        if (den != 0) {
            const std::int64_t expected = reference(num, 1000000, den < 0 ? -den : den) * (den < 0 ? -1 : 1);
            MOW_CHECK(decimal(num, den).raw() == expected);
        }
    }
}

MOW_TEST(amount_large_products_use_the_whole_128_bits) {
    Pcg32 rng(31, 2);
    for (int i = 0; i < 20000; ++i) {
        // Times one is itself, even when the product between needs more than 64 bits.
        const Amount big = millionths(draw(rng, 63));
        MOW_CHECK(mow::sim::times(big, Fixed::one()) == big);
        // Twice a half, give or take the half millionth rounded.
        const Amount halved = mow::sim::times(big, Fixed::from_ratio(1, 2));
        MOW_CHECK(mow::sim::abs(halved * 2 - big) <= millionths(1));
    }
    MOW_CHECK(mow::sim::times(units(1000000000), Fixed::from_int(1000)) == units(1000000000000));
    MOW_CHECK(mow::sim::times(Amount::max(), Fixed::from_int(2)) == Amount::max());
    MOW_CHECK(mow::sim::times(Amount::max(), Fixed::from_int(-2)) == Amount::min());
    MOW_CHECK(mow::sim::times(Amount::min(), Fixed::min()) == Amount::max());
}

MOW_TEST(amount_times_an_amount_applies_a_rate_to_a_price) {
    MOW_CHECK(mow::sim::product(units(715), decimal(1, 10)) == decimal(715, 10));   // a tenth of 715
    MOW_CHECK(mow::sim::product(units(260), Amount::zero()) == Amount::zero());
    MOW_CHECK(mow::sim::product(millionths(5), decimal(1, 10)) == millionths(1));   // half a millionth rounds away
    MOW_CHECK(mow::sim::product(millionths(-5), decimal(1, 10)) == millionths(-1));
    MOW_CHECK(mow::sim::product(Amount::max(), units(2)) == Amount::max() && mow::sim::product(Amount::max(), units(-2)) == Amount::min());
    Pcg32 rng(31, 6);
    for (int i = 0; i < 20000; ++i) {
        const std::int64_t a = draw(rng, 31), b = draw(rng, 31);
        MOW_CHECK(mow::sim::product(millionths(a), millionths(b)).raw() == reference(a, b, 1000000));
        const Amount big = millionths(draw(rng, 62));
        MOW_CHECK(mow::sim::product(big, Amount::one()) == big);
    }
}

MOW_TEST(amount_shares_of_a_price_add_up_to_exactly_the_price) {
    MOW_CHECK(mow::sim::share(units(260), 1, 3) == millionths(86666666));
    MOW_CHECK(mow::sim::share(units(-260), 1, 3) == millionths(-86666666));
    MOW_CHECK(mow::sim::share(units(260), 3, 3) == units(260) && mow::sim::share(units(260), 9, 3) == units(260));
    MOW_CHECK(mow::sim::share(units(260), 0, 0) == units(260) && mow::sim::share(units(260), 0, 7) == Amount::zero());
    MOW_CHECK(mow::sim::share(Amount::max(), UINT32_MAX - 1, UINT32_MAX) < Amount::max());
    MOW_CHECK(mow::sim::share(Amount::max(), UINT32_MAX - 1, UINT32_MAX) > units(9000000000000));
    Pcg32 rng(31, 3);
    for (int job = 0; job < 300; ++job) {
        const Amount price = millionths(static_cast<std::int64_t>(rng.bounded(2000000000)) * 5);
        const std::uint32_t ticks = 1 + rng.bounded(2000);
        Amount paid, before;
        for (std::uint32_t done = 0; done < ticks; ++done) {
            const Amount after = mow::sim::share(price, done + 1, ticks);
            MOW_CHECK(after >= before);   // never a refund part way
            paid += after - before;
            before = after;
        }
        MOW_CHECK(paid == price);
    }
}

MOW_TEST(amount_per_tick_is_exact_for_the_game_datas_rates) {
    MOW_CHECK(mow::sim::per_tick(decimal(1, 1000)) == millionths(50));
    MOW_CHECK(mow::sim::per_tick(units(60)) == units(3));
    MOW_CHECK(mow::sim::per_tick(decimal(-5, 100)) == millionths(-2500));
    Pcg32 rng(31, 4);
    for (int i = 0; i < 20000; ++i) {
        const Amount rate = millionths(static_cast<std::int64_t>(rng.bounded(100000000)) * 100);   // four decimals
        MOW_CHECK(mow::sim::per_tick(rate) * 20 == rate);
    }
}

MOW_TEST(amount_converts_to_and_from_fixed) {
    MOW_CHECK(mow::sim::amount_of(Fixed::from_int(3)) == units(3) && mow::sim::fixed_of(units(3)) == Fixed::from_int(3));
    MOW_CHECK(mow::sim::amount_of(Fixed::from_raw(1)) == millionths(15));   // 1/65536 is 15.26 millionths
    MOW_CHECK(mow::sim::ratio(units(3), units(4)) == Fixed::from_ratio(3, 4));
    MOW_CHECK(mow::sim::ratio(units(1), Amount::zero()) == Fixed::max());
    MOW_CHECK(mow::sim::amount_of(Fixed::max()) == Amount::max() && mow::sim::amount_of(Fixed::min()) == Amount::min());
    Pcg32 rng(31, 5);
    for (int i = 0; i < 20000; ++i) {
        const Fixed value = Fixed::from_raw(draw(rng, 55));   // within Amount's range
        MOW_CHECK(mow::sim::fixed_of(mow::sim::amount_of(value)) == value);
    }
}

MOW_TEST(amount_serializes_as_its_raw_count) {
    mow::sim::ByteWriter out;
    const Amount values[] = {Amount::zero(), decimal(-776, 10), Amount::max(), Amount::min()};
    for (const Amount value : values) out.i64(value.raw());
    mow::sim::ByteReader in(out.data());
    for (const Amount value : values) MOW_CHECK(Amount::from_raw(in.i64()) == value);
    MOW_CHECK(in.ok() && in.remaining() == 0);
}
