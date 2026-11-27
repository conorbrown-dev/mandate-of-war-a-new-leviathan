#include "mow/sim/amount.hpp"

namespace mow::sim {

namespace {

std::uint64_t magnitude_of(std::int64_t v) noexcept {
    return v < 0 ? static_cast<std::uint64_t>(0) - static_cast<std::uint64_t>(v) : static_cast<std::uint64_t>(v);
}

enum class Rounding { Nearest, TowardZero };

// a * b / den on magnitudes, with a 128-bit product between, given back with the sign applied and
// saturated. den must be at most 2^63; zero saturates (or gives zero for zero over zero).
std::int64_t scale(std::uint64_t a, std::uint64_t b, std::uint64_t den, bool negative, Rounding rounding) noexcept {
    const std::int64_t limit = negative ? Amount::kMinRaw : Amount::kMaxRaw;
    const detail::U128 product = detail::mul_u64(a, b);
    if (den == 0) return (product.hi == 0 && product.lo == 0) ? 0 : limit;
    if (product.hi >= den) return limit;   // the quotient would not fit in 64 bits
    std::uint64_t quotient = 0;
    std::uint64_t remainder = 0;
    if (product.hi == 0) {
        quotient = product.lo / den;
        remainder = product.lo % den;
    } else {
        // Restoring long division. remainder < den <= 2^63, so doubling it cannot overflow.
        remainder = product.hi;
        for (int bit = 63; bit >= 0; --bit) {
            remainder = (remainder << 1) | ((product.lo >> bit) & 1u);
            quotient <<= 1;
            if (remainder >= den) {
                remainder -= den;
                quotient |= 1u;
            }
        }
    }
    if (rounding == Rounding::Nearest && remainder >= den - remainder) {
        if (quotient == UINT64_MAX) return limit;
        ++quotient;
    }
    if (quotient > static_cast<std::uint64_t>(Amount::kMaxRaw)) return limit;
    const std::int64_t value = static_cast<std::int64_t>(quotient);
    return negative ? -value : value;
}

}  // namespace

Amount Amount::from_ratio(std::int64_t num, std::int64_t den) noexcept {
    return from_raw(scale(magnitude_of(num), static_cast<std::uint64_t>(kOneRaw), magnitude_of(den),
                          (num < 0) != (den < 0), Rounding::Nearest));
}

Amount operator*(Amount a, std::int64_t count) noexcept {
    return Amount::from_raw(scale(magnitude_of(a.raw()), magnitude_of(count), 1, (a.raw() < 0) != (count < 0), Rounding::Nearest));
}

Amount times(Amount amount, Fixed factor) noexcept {
    return Amount::from_raw(scale(magnitude_of(amount.raw()), magnitude_of(factor.raw()),
                                  static_cast<std::uint64_t>(Fixed::kOneRaw), (amount.raw() < 0) != (factor.raw() < 0),
                                  Rounding::Nearest));
}

Amount product(Amount a, Amount b) noexcept {
    return Amount::from_raw(scale(magnitude_of(a.raw()), magnitude_of(b.raw()), static_cast<std::uint64_t>(Amount::kOneRaw),
                                  (a.raw() < 0) != (b.raw() < 0), Rounding::Nearest));
}

Amount share(Amount total, std::uint32_t part, std::uint32_t whole) noexcept {
    if (part >= whole) return total;
    return Amount::from_raw(scale(magnitude_of(total.raw()), part, whole, total.raw() < 0, Rounding::TowardZero));
}

Amount per_tick(Amount per_second) noexcept {
    return Amount::from_raw(scale(magnitude_of(per_second.raw()), 1, kTicksPerSecond, per_second.raw() < 0, Rounding::Nearest));
}

Fixed ratio(Amount a, Amount b) noexcept { return Fixed::from_ratio(a.raw(), b.raw()); }

Amount amount_of(Fixed value) noexcept {
    return Amount::from_raw(scale(magnitude_of(value.raw()), static_cast<std::uint64_t>(Amount::kOneRaw),
                                  static_cast<std::uint64_t>(Fixed::kOneRaw), value.raw() < 0, Rounding::Nearest));
}

Fixed fixed_of(Amount value) noexcept { return Fixed::from_ratio(value.raw(), Amount::kOneRaw); }

}  // namespace mow::sim
