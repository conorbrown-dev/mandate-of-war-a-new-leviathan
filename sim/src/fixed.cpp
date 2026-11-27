#include "mow/sim/fixed.hpp"

namespace mow::sim {

namespace detail {

U128 mul_u64(std::uint64_t a, std::uint64_t b) noexcept {
    const std::uint64_t a_lo = a & 0xFFFFFFFFu, a_hi = a >> 32;
    const std::uint64_t b_lo = b & 0xFFFFFFFFu, b_hi = b >> 32;
    const std::uint64_t ll = a_lo * b_lo;
    const std::uint64_t lh = a_lo * b_hi;
    const std::uint64_t hl = a_hi * b_lo;
    const std::uint64_t hh = a_hi * b_hi;
    // cross cannot overflow: each term is below 2^64 - 2^33 + 1 and ll >> 32 is below 2^32.
    const std::uint64_t cross = (ll >> 32) + (lh & 0xFFFFFFFFu) + (hl & 0xFFFFFFFFu);
    U128 result{};
    result.lo = (ll & 0xFFFFFFFFu) | (cross << 32);
    result.hi = hh + (lh >> 32) + (hl >> 32) + (cross >> 32);
    return result;
}

std::int64_t mul_raw(std::int64_t a, std::int64_t b) noexcept {
    const bool negative = (a < 0) != (b < 0);
    const std::uint64_t ua = a < 0 ? static_cast<std::uint64_t>(0) - static_cast<std::uint64_t>(a) : static_cast<std::uint64_t>(a);
    const std::uint64_t ub = b < 0 ? static_cast<std::uint64_t>(0) - static_cast<std::uint64_t>(b) : static_cast<std::uint64_t>(b);
    const std::uint64_t saturated = static_cast<std::uint64_t>(Fixed::kMaxRaw);
    std::uint64_t magnitude = 0;
    constexpr std::uint64_t kSmall = std::uint64_t{1} << 31;
    if (ua < kSmall && ub < kSmall) {
        magnitude = ((ua * ub) + 0x8000u) >> Fixed::kFractionBits;  // product < 2^62: cannot overflow
    } else {
        U128 product = mul_u64(ua, ub);
        product.lo += 0x8000u;  // round half away from zero (we work on the magnitude)
        if (product.lo < 0x8000u) ++product.hi;
        if ((product.hi >> Fixed::kFractionBits) != 0) {
            magnitude = saturated + 1;  // forces saturation below
        } else {
            magnitude = (product.hi << (64 - Fixed::kFractionBits)) | (product.lo >> Fixed::kFractionBits);
        }
    }
    if (magnitude > saturated) return negative ? Fixed::kMinRaw : Fixed::kMaxRaw;
    const std::int64_t value = static_cast<std::int64_t>(magnitude);
    return negative ? -value : value;
}

std::uint64_t muldiv_u64(std::uint64_t a, std::uint64_t b, std::uint64_t d) noexcept {
    const U128 product = mul_u64(a, b);
    if (product.hi >= d) return UINT64_MAX;  // the quotient would need more than 64 bits
    std::uint64_t quotient = 0, remainder = 0;
    if (product.hi == 0) {
        quotient = product.lo / d;
        remainder = product.lo % d;
    } else {
        // Restoring long division of (hi:lo) by d. The remainder stays below d, but d may use all
        // 64 bits, so the bit shifted out of it is kept.
        remainder = product.hi;
        for (int bit = 63; bit >= 0; --bit) {
            const bool carry = (remainder >> 63) != 0;
            remainder = (remainder << 1) | ((product.lo >> bit) & 1u);
            quotient <<= 1;
            if (carry || remainder >= d) {
                remainder -= d;
                quotient |= 1u;
            }
        }
    }
    if (remainder >= d - remainder && quotient != UINT64_MAX) ++quotient;
    return quotient;
}

std::int64_t div_scaled(std::uint64_t num_mag, std::uint64_t den_mag, bool negative) noexcept {
    const std::uint64_t saturated = static_cast<std::uint64_t>(Fixed::kMaxRaw);
    const std::int64_t limit = negative ? Fixed::kMinRaw : Fixed::kMaxRaw;
    if (den_mag == 0) return num_mag == 0 ? 0 : limit;
    std::uint64_t quotient = 0;
    if (num_mag < (std::uint64_t{1} << 47)) {
        const std::uint64_t scaled = num_mag << Fixed::kFractionBits;
        quotient = (scaled + den_mag / 2) / den_mag;  // half rounds up on the magnitude: away from zero
    } else {
        // (hi:lo) = num_mag * 2^16 as 128 bits; restoring long division by den_mag.
        const std::uint64_t hi = num_mag >> (64 - Fixed::kFractionBits);
        const std::uint64_t lo = num_mag << Fixed::kFractionBits;
        if (hi >= den_mag) return limit;
        std::uint64_t remainder = hi;
        for (int bit = 63; bit >= 0; --bit) {
            remainder = (remainder << 1) | ((lo >> bit) & 1u);  // remainder < den_mag <= 2^63: no overflow
            quotient <<= 1;
            if (remainder >= den_mag) {
                remainder -= den_mag;
                quotient |= 1u;
            }
        }
        if (remainder >= den_mag - remainder) {
            if (quotient == UINT64_MAX) return limit;
            ++quotient;
        }
    }
    if (quotient > saturated) return limit;
    const std::int64_t value = static_cast<std::int64_t>(quotient);
    return negative ? -value : value;
}

}  // namespace detail

std::uint64_t isqrt_u64(std::uint64_t n) noexcept {
    std::uint64_t result = 0;
    std::uint64_t bit = std::uint64_t{1} << 62;
    while (bit > n) bit >>= 2;
    while (bit != 0) {
        if (n >= result + bit) {
            n -= result + bit;
            result = (result >> 1) + bit;
        } else {
            result >>= 1;
        }
        bit >>= 2;
    }
    return result;
}

Fixed mul_div(Fixed value, std::int64_t num, std::int64_t den) noexcept {
    const auto magnitude = [](std::int64_t v) {
        return v < 0 ? static_cast<std::uint64_t>(0) - static_cast<std::uint64_t>(v) : static_cast<std::uint64_t>(v);
    };
    const bool negative = ((value.raw() < 0) != (num < 0)) != (den < 0);
    const Fixed limit = negative ? Fixed::min() : Fixed::max();
    if (den == 0) return value.raw() == 0 || num == 0 ? Fixed::zero() : limit;
    const std::uint64_t result = detail::muldiv_u64(magnitude(value.raw()), magnitude(num), magnitude(den));
    if (result > static_cast<std::uint64_t>(Fixed::kMaxRaw)) return limit;
    const std::int64_t raw = static_cast<std::int64_t>(result);
    return Fixed::from_raw(negative ? -raw : raw);
}

Fixed sqrt(Fixed v) noexcept {
    if (v.raw() <= 0) return Fixed::zero();
    const std::uint64_t raw = static_cast<std::uint64_t>(v.raw());
    // sqrt(raw / 2^16) * 2^16 = sqrt(raw * 2^16). Above 2^48 the shift would overflow, so take
    // sqrt(raw) * 2^8 instead; the dropped bits are far below the type's resolution at that size.
    const std::uint64_t result = raw < (std::uint64_t{1} << 48) ? isqrt_u64(raw << Fixed::kFractionBits)
                                                               : isqrt_u64(raw) << (Fixed::kFractionBits / 2);
    return Fixed::from_raw(static_cast<std::int64_t>(result));
}

Fixed length_squared(Fixed x, Fixed y) noexcept { return x * x + y * y; }

Fixed length(Fixed x, Fixed y) noexcept { return sqrt(length_squared(x, y)); }

}  // namespace mow::sim
