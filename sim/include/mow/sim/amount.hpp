#pragma once
// Deterministic decimal arithmetic for amounts that accumulate: stores of materials and fuel,
// costs and use rates, supplies, health and damage.
//
// Amount is a signed 64-bit count of millionths, so every decimal in the game data (0.001, 77.6)
// is held exactly and a thousand charges of 0.001 add up to exactly 1. Range about +-9.2e12.
// Positions, speeds, distances and angles stay in Fixed; times are whole ticks.
//
// Rules (tested in sim/tests/test_amount.cpp), the same as Fixed's:
//  * Every operation is defined for every input. Nothing overflows; results saturate at
//    kMaxRaw / kMinRaw, and kMinRaw is -kMaxRaw so negation and abs never overflow.
//  * Rounding is half away from zero, except share(), which rounds toward zero.
//  * Division by zero saturates by the sign of the numerator (0 / 0 is 0).
//  * No floating point and no libm anywhere.
#include <compare>
#include <concepts>
#include <cstdint>

#include "mow/sim/fixed.hpp"
#include "mow/sim/ticks.hpp"

namespace mow::sim {

class Amount;
Amount repeated(Amount a, std::int64_t count) noexcept;

class Amount {
public:
    static constexpr std::int64_t kOneRaw = 1000000;
    static constexpr std::int64_t kMaxRaw = INT64_MAX;
    static constexpr std::int64_t kMinRaw = -INT64_MAX;

    constexpr Amount() noexcept = default;

    // A count of millionths.
    static constexpr Amount from_raw(std::int64_t raw) noexcept { return Amount(raw < kMinRaw ? kMinRaw : raw); }
    // Whole units; saturates. Only whole numbers: a decimal argument must not compile, since it
    // would be cut to a whole one.
    template <std::integral Whole>
    static constexpr Amount from_int(Whole whole_units) noexcept {
        const std::int64_t value = static_cast<std::int64_t>(whole_units);
        constexpr std::int64_t limit = kMaxRaw / kOneRaw;
        if (value > limit) return Amount(kMaxRaw);
        if (value < -limit) return Amount(kMinRaw);
        return Amount(value * kOneRaw);
    }
    // num / den to the nearest millionth: from_ratio(776, 10) is 77.6.
    template <std::integral Num, std::integral Den>
    static Amount from_ratio(Num num, Den den) noexcept {
        return quotient(static_cast<std::int64_t>(num), static_cast<std::int64_t>(den));
    }
    static constexpr Amount max() noexcept { return Amount(kMaxRaw); }
    static constexpr Amount min() noexcept { return Amount(kMinRaw); }
    static constexpr Amount zero() noexcept { return Amount(0); }
    static constexpr Amount one() noexcept { return Amount(kOneRaw); }

    constexpr std::int64_t raw() const noexcept { return raw_; }
    // Whole units, toward negative infinity.
    constexpr std::int64_t floor_int() const noexcept {
        const std::int64_t whole = raw_ / kOneRaw;
        return raw_ % kOneRaw < 0 ? whole - 1 : whole;
    }
    // Nearest whole number of units, halves away from zero.
    constexpr std::int64_t round_int() const noexcept {
        const std::int64_t whole = raw_ / kOneRaw, rest = raw_ % kOneRaw;
        if (rest >= kOneRaw / 2) return whole + 1;
        return rest <= -(kOneRaw / 2) ? whole - 1 : whole;
    }

    friend constexpr Amount operator+(Amount a, Amount b) noexcept { return Amount(sat_add(a.raw_, b.raw_)); }
    friend constexpr Amount operator-(Amount a, Amount b) noexcept { return Amount(sat_add(a.raw_, -b.raw_)); }
    friend constexpr Amount operator-(Amount a) noexcept { return Amount(-a.raw_); }
    // So many of an amount: five tanks at their price. Only whole counts: multiplying by 0.25 must
    // not compile (it would multiply by 0). Use times() with a Fixed, or product() with an Amount.
    template <std::integral Count>
    friend Amount operator*(Amount a, Count count) noexcept { return repeated(a, static_cast<std::int64_t>(count)); }
    constexpr Amount& operator+=(Amount o) noexcept { return *this = *this + o; }
    constexpr Amount& operator-=(Amount o) noexcept { return *this = *this - o; }

    constexpr auto operator<=>(const Amount&) const noexcept = default;

private:
    explicit constexpr Amount(std::int64_t raw) noexcept : raw_(raw) {}
    static Amount quotient(std::int64_t num, std::int64_t den) noexcept;
    static constexpr std::int64_t sat_add(std::int64_t a, std::int64_t b) noexcept {
        const std::int64_t sum = static_cast<std::int64_t>(static_cast<std::uint64_t>(a) + static_cast<std::uint64_t>(b));
        if (((a ^ sum) & (b ^ sum)) < 0) return a < 0 ? kMinRaw : kMaxRaw;
        return sum < kMinRaw ? kMinRaw : sum;
    }
    std::int64_t raw_ = 0;
};

// What operator* does: a, count times over, saturating.
Amount repeated(Amount a, std::int64_t count) noexcept;

constexpr Amount abs(Amount v) noexcept { return v < Amount::zero() ? -v : v; }
constexpr Amount min(Amount a, Amount b) noexcept { return b < a ? b : a; }
constexpr Amount max(Amount a, Amount b) noexcept { return a < b ? b : a; }
constexpr Amount clamp(Amount v, Amount lo, Amount hi) noexcept { return v < lo ? lo : (hi < v ? hi : v); }

// An amount times a Fixed factor: a per-metre burn times the metres driven.
Amount times(Amount amount, Fixed factor) noexcept;

// An amount times an amount: a price times a discount rate.
Amount product(Amount a, Amount b) noexcept;

// part/whole of a total, rounded toward zero. All of it once part reaches whole (or whole is 0).
// Charging share(price, done + 1, ticks) - share(price, done, ticks) on each tick of work adds
// up to exactly the price.
Amount share(Amount total, std::uint32_t part, std::uint32_t whole) noexcept;

// What a per-second amount adds in one tick. Exact for any rate with up to four decimals.
Amount per_tick(Amount per_second) noexcept;

// a / b as a Fixed: the fraction of health left.
Fixed ratio(Amount a, Amount b) noexcept;

// Between the two types, to the nearest value the other can hold. A Fixed within Amount's range
// survives the round trip unchanged.
Amount amount_of(Fixed value) noexcept;
Fixed fixed_of(Amount value) noexcept;

}  // namespace mow::sim

// As for Fixed (fixed.hpp): not defined, so that asking for Amount's limits does not compile.
template <>
class std::numeric_limits<mow::sim::Amount>;
