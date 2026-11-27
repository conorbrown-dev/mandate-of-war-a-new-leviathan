#pragma once
// Deterministic fixed-point arithmetic for the simulation.
//
// Fixed is a signed 64-bit raw value with 16 fractional bits (Q47.16): one game
// metre is 65536 raw. Resolution is about 15 micrometres, range about +-1.4e14.
//
// Rules (tested in sim/tests/test_fixed.cpp):
//  * Every operation is defined for every input. Nothing overflows (signed
//    overflow is undefined behavior); results saturate at kMaxRaw / kMinRaw.
//    kMinRaw is -kMaxRaw so negation and abs never overflow.
//  * Multiplication and division round half away from zero.
//  * Division by zero saturates by the sign of the numerator (0 / 0 is 0).
//  * No floating point and no libm anywhere.
#include <compare>
#include <cstdint>
#include <limits>

namespace mow::sim {

namespace detail {
struct U128 {
    std::uint64_t hi;
    std::uint64_t lo;
};
// Full 64x64 -> 128-bit product (no __int128; MSVC lacks it).
U128 mul_u64(std::uint64_t a, std::uint64_t b) noexcept;
// Raw result of round(num_mag * 2^16 / den_mag) with sign applied and saturation.
std::int64_t div_scaled(std::uint64_t num_mag, std::uint64_t den_mag, bool negative) noexcept;
std::int64_t mul_raw(std::int64_t a, std::int64_t b) noexcept;
// round(a * b / d) with a 128-bit product, halves up; UINT64_MAX when it does not fit. d is not 0.
std::uint64_t muldiv_u64(std::uint64_t a, std::uint64_t b, std::uint64_t d) noexcept;
}  // namespace detail

// floor(sqrt(n)).
std::uint64_t isqrt_u64(std::uint64_t n) noexcept;

class Fixed {
public:
    static constexpr int kFractionBits = 16;
    static constexpr std::int64_t kOneRaw = std::int64_t{1} << kFractionBits;
    static constexpr std::int64_t kMaxRaw = INT64_MAX;
    static constexpr std::int64_t kMinRaw = -INT64_MAX;

    constexpr Fixed() noexcept = default;

    static constexpr Fixed from_raw(std::int64_t raw) noexcept { return Fixed(raw < kMinRaw ? kMinRaw : raw); }
    // Whole units; saturates.
    static constexpr Fixed from_int(std::int64_t value) noexcept {
        constexpr std::int64_t limit = kMaxRaw / kOneRaw;
        if (value > limit) return Fixed(kMaxRaw);
        if (value < -limit) return Fixed(kMinRaw);
        return Fixed(value * kOneRaw);
    }
    // num / den, rounded; den == 0 saturates (see header comment).
    static Fixed from_ratio(std::int64_t num, std::int64_t den) noexcept {
        const bool negative = (num < 0) != (den < 0);
        return Fixed(detail::div_scaled(magnitude(num), magnitude(den), negative));
    }
    static constexpr Fixed max() noexcept { return Fixed(kMaxRaw); }
    static constexpr Fixed min() noexcept { return Fixed(kMinRaw); }
    static constexpr Fixed zero() noexcept { return Fixed(0); }
    static constexpr Fixed one() noexcept { return Fixed(kOneRaw); }

    constexpr std::int64_t raw() const noexcept { return raw_; }
    // Floor toward negative infinity.
    constexpr std::int64_t floor_int() const noexcept {
        if (raw_ >= 0) return raw_ >> kFractionBits;
        const std::uint64_t m = magnitude(raw_);
        return -static_cast<std::int64_t>(m >> kFractionBits) - (((m & static_cast<std::uint64_t>(kOneRaw - 1)) != 0) ? 1 : 0);
    }
    // Nearest whole number, halves away from zero.
    constexpr std::int64_t round_int() const noexcept {
        constexpr std::int64_t half = kOneRaw / 2;
        return raw_ >= 0 ? (raw_ >> kFractionBits) + (((raw_ & (kOneRaw - 1)) >= half) ? 1 : 0)
                         : -(((-raw_) >> kFractionBits) + ((((-raw_) & (kOneRaw - 1)) >= half) ? 1 : 0));
    }

    friend constexpr Fixed operator+(Fixed a, Fixed b) noexcept { return Fixed(sat_add(a.raw_, b.raw_)); }
    friend constexpr Fixed operator-(Fixed a, Fixed b) noexcept { return Fixed(sat_add(a.raw_, -b.raw_)); }
    friend constexpr Fixed operator-(Fixed a) noexcept { return Fixed(-a.raw_); }
    friend Fixed operator*(Fixed a, Fixed b) noexcept { return Fixed(detail::mul_raw(a.raw_, b.raw_)); }
    friend Fixed operator/(Fixed a, Fixed b) noexcept {
        return Fixed(detail::div_scaled(magnitude(a.raw_), magnitude(b.raw_), (a.raw_ < 0) != (b.raw_ < 0)));
    }
    constexpr Fixed& operator+=(Fixed o) noexcept { return *this = *this + o; }
    constexpr Fixed& operator-=(Fixed o) noexcept { return *this = *this - o; }
    Fixed& operator*=(Fixed o) noexcept { return *this = *this * o; }
    Fixed& operator/=(Fixed o) noexcept { return *this = *this / o; }

    constexpr auto operator<=>(const Fixed&) const noexcept = default;

private:
    explicit constexpr Fixed(std::int64_t raw) noexcept : raw_(raw) {}
    static constexpr std::uint64_t magnitude(std::int64_t v) noexcept {
        return v < 0 ? static_cast<std::uint64_t>(0) - static_cast<std::uint64_t>(v) : static_cast<std::uint64_t>(v);
    }
    static constexpr std::int64_t sat_add(std::int64_t a, std::int64_t b) noexcept {
        const std::int64_t sum = static_cast<std::int64_t>(static_cast<std::uint64_t>(a) + static_cast<std::uint64_t>(b));
        if (((a ^ sum) & (b ^ sum)) < 0) return a < 0 ? kMinRaw : kMaxRaw;
        return sum < kMinRaw ? kMinRaw : sum;
    }
    std::int64_t raw_ = 0;
};

// num / den as a constant, rounded as from_ratio rounds: fixed_ratio(11, 5) is 2.2 to the nearest
// 1/65536. For constexpr values and tables, and compile time only: a zero denominator, or a value or
// denominator too large for the sum, does not compile.
consteval Fixed fixed_ratio(std::int64_t num, std::int64_t den) {
    const auto magnitude = [](std::int64_t v) {
        return v < 0 ? static_cast<std::uint64_t>(0) - static_cast<std::uint64_t>(v) : static_cast<std::uint64_t>(v);
    };
    const std::uint64_t n = magnitude(num), d = magnitude(den);
    if (d == 0) throw "fixed_ratio: the denominator is zero";
    if (d > (std::uint64_t{1} << 46)) throw "fixed_ratio: the denominator is too large";
    const std::uint64_t whole = n / d, rest = n % d;
    if (whole >= static_cast<std::uint64_t>(Fixed::kMaxRaw / Fixed::kOneRaw)) throw "fixed_ratio: out of range";
    const std::uint64_t one = static_cast<std::uint64_t>(Fixed::kOneRaw);
    // rest < d <= 2^46, so twice rest times 2^16, plus d, stays below 2^64.
    const std::int64_t raw = static_cast<std::int64_t>(whole * one + (rest * one * 2 + d) / (d * 2));
    return Fixed::from_raw((num < 0) != (den < 0) ? -raw : raw);
}

// value * num / den, rounded half away from zero. The product is held in 128 bits and divided once,
// so nothing is lost to a rounded quotient first. Saturates; a zero den saturates by the sign of
// value * num (and gives 0 when that is 0).
Fixed mul_div(Fixed value, std::int64_t num, std::int64_t den) noexcept;

constexpr Fixed abs(Fixed v) noexcept { return v < Fixed::zero() ? -v : v; }
constexpr Fixed min(Fixed a, Fixed b) noexcept { return b < a ? b : a; }
constexpr Fixed max(Fixed a, Fixed b) noexcept { return a < b ? b : a; }
constexpr Fixed clamp(Fixed v, Fixed lo, Fixed hi) noexcept { return v < lo ? lo : (hi < v ? hi : v); }

// Square root, rounded down. Negative input gives zero.
Fixed sqrt(Fixed v) noexcept;
// sqrt(x*x + y*y).
Fixed length(Fixed x, Fixed y) noexcept;
// x*x + y*y, saturating. Prefer this to length() for comparisons.
Fixed length_squared(Fixed x, Fixed y) noexcept;

}  // namespace mow::sim

// Declared and never defined, so that std::numeric_limits<Fixed> does not compile. The primary
// template would answer zero, also for infinity(). Write Fixed::max() or Fixed::min().
template <>
class std::numeric_limits<mow::sim::Fixed>;
