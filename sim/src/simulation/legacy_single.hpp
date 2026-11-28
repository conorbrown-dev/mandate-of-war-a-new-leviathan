#pragma once

// The 32-bit binary arithmetic of the old simulation, done in whole numbers.
//
// Some timers and progress bars were sums and products in IEEE single precision, and finish a tick
// away from what the same figures give in exact arithmetic: 360 m of steel line is repaired in 325
// ticks, not 324, and one unit takes a control point in 101 ticks, not 100. The user chose to keep
// every finishing tick. Where one depends on the way single precision rounds for any input (not
// just on a handful of table values that can be counted once, as FOB assembly is), the rule keeps
// its number in this type.
//
// A Single is a whole mantissa of at most 24 bits and a power of two. Every operation takes the
// exact result and rounds it to 24 bits, to nearest with ties to the even mantissa, which is what
// IEEE 754 single precision does. Only its normal range is modelled: there are no infinities, NaNs,
// subnormals or negative zero, and the game's timers come nowhere near those.
// tests/test_legacy_single.cpp checks every operation against the compiler's own single precision.
//
// New rules must not use this: tools/check_sim_purity.py counts every use, and a new one fails.
// To give a timer its exact figure instead, replace its Single arithmetic with whole ticks; that
// is a rule change, to be made and approved as one.

#include <compare>
#include <cstdint>
#include <optional>

#include "mow/sim/fixed.hpp"

namespace rts::legacy {

class Single {
public:
    constexpr Single() noexcept = default;   // zero

    static Single from_int(std::int64_t value) noexcept { return rounded(value < 0, magnitude(value), 0, false); }

    // The single nearest num / den (den above 0): from_ratio(1, 5) is the literal 0.2 in single
    // precision, and from_ratio(1, 300) what 1/300 gives when divided in it.
    static Single from_ratio(std::int64_t num, std::int64_t den) noexcept {
        std::uint64_t quotient = magnitude(num) / static_cast<std::uint64_t>(den);
        std::uint64_t rest = magnitude(num) % static_cast<std::uint64_t>(den);
        if (quotient == 0 && rest == 0) return Single();
        int exponent = 0;
        // Two bits more than are kept, so that what is left over only has to be known to be nothing.
        while (quotient < (std::uint64_t{1} << (kBits + 1))) {
            quotient <<= 1;
            rest <<= 1;
            if (rest >= static_cast<std::uint64_t>(den)) {
                quotient |= 1;
                rest -= static_cast<std::uint64_t>(den);
            }
            --exponent;
        }
        return rounded(num < 0, quotient, exponent, rest != 0);
    }

    // The single nearest a Fixed.
    static Single from_fixed(mow::sim::Fixed value) noexcept {
        return rounded(value.raw() < 0, magnitude(value.raw()), -mow::sim::Fixed::kFractionBits, false);
    }

    // The least whole number not below this one (std::ceil), saturating.
    std::int64_t ceil_int() const noexcept {
        if (mantissa_ == 0) return 0;
        const std::uint64_t size = magnitude(mantissa_);
        std::int64_t whole = 0;
        bool part = false;   // something is left over below one
        if (exponent_ >= 0) {
            whole = exponent_ > 38 ? mow::sim::Fixed::kMaxRaw : static_cast<std::int64_t>(size << exponent_);
        } else if (exponent_ > -kBits) {
            whole = static_cast<std::int64_t>(size >> -exponent_);
            part = (size & ((std::uint64_t{1} << -exponent_) - 1)) != 0;
        } else {
            part = true;
        }
        if (mantissa_ < 0) return -whole;
        return part ? whole + 1 : whole;
    }

    // The nearest whole number, halves away from zero (std::lround), saturating.
    std::int64_t round_int() const noexcept {
        const std::uint64_t size = magnitude(mantissa_);
        std::int64_t whole = 0;
        if (exponent_ >= 0) {
            whole = exponent_ > 38 && size != 0 ? mow::sim::Fixed::kMaxRaw
                                                : static_cast<std::int64_t>(size << (exponent_ > 38 ? 0 : exponent_));
        } else if (exponent_ > -40) {
            whole = static_cast<std::int64_t>((size + (std::uint64_t{1} << (-exponent_ - 1))) >> -exponent_);
        }
        return mantissa_ < 0 ? -whole : whole;
    }

    // The nearest Fixed, halves away from zero, saturating.
    mow::sim::Fixed to_fixed() const noexcept {
        const std::uint64_t size = magnitude(mantissa_);
        const int shift = exponent_ + mow::sim::Fixed::kFractionBits;
        std::uint64_t raw = 0;
        if (shift >= 0) {
            raw = shift > 38 && size != 0 ? static_cast<std::uint64_t>(mow::sim::Fixed::kMaxRaw) : size << (shift > 38 ? 0 : shift);
        } else if (shift > -40) {
            raw = (size + (std::uint64_t{1} << (-shift - 1))) >> -shift;
        }
        const auto result = static_cast<std::int64_t>(raw);
        return mow::sim::Fixed::from_raw(mantissa_ < 0 ? -result : result);
    }

    friend Single operator+(Single a, Single b) noexcept {
        if (a.mantissa_ == 0) return b;
        if (b.mantissa_ == 0) return a;
        // Both mantissas are full, so the larger exponent is the larger size.
        if (a.exponent_ < b.exponent_) {
            const Single other = a;
            a = b;
            b = other;
        }
        const int apart = a.exponent_ - b.exponent_;
        // b is then under an eighth of a's last place: too small to move a, even down from a power of two.
        if (apart > kBits + 2) return a;
        const std::int64_t sum = static_cast<std::int64_t>(a.mantissa_) * (std::int64_t{1} << apart) + b.mantissa_;
        return rounded(sum < 0, magnitude(sum), b.exponent_, false);
    }
    friend Single operator-(Single a) noexcept {
        a.mantissa_ = -a.mantissa_;
        return a;
    }
    friend Single operator-(Single a, Single b) noexcept { return a + -b; }
    friend Single operator*(Single a, Single b) noexcept {
        const std::int64_t product = static_cast<std::int64_t>(a.mantissa_) * b.mantissa_;
        return rounded(product < 0, magnitude(product), a.exponent_ + b.exponent_, false);
    }

    // There is no infinity here: dividing by zero gives zero, and no rule does it.
    friend Single operator/(Single a, Single b) noexcept {
        if (a.mantissa_ == 0 || b.mantissa_ == 0) return Single();
        const std::int64_t top = b.mantissa_ < 0 ? -static_cast<std::int64_t>(a.mantissa_) : a.mantissa_;
        // The quotient of the mantissas, rounded once; moving its power of two rounds nothing.
        Single result = from_ratio(top, static_cast<std::int64_t>(magnitude(b.mantissa_)));
        result.exponent_ += a.exponent_ - b.exponent_;
        return result;
    }

    constexpr bool operator==(const Single&) const noexcept = default;
    // Rounding never changes the sign of a difference, so its sign orders the two.
    friend std::strong_ordering operator<=>(Single a, Single b) noexcept { return (a - b).mantissa_ <=> 0; }

    // How many ticks of 50 ms the old countdown of this many milliseconds took: the fewest whole
    // ticks that last at least as long (edge::ticks_covering, in whole numbers). None for zero or
    // less; spans from 50,000,000,000 ms (as a single, 49,999,998,976) stop at 1,000,000,000 ticks.
    std::uint32_t ticks_covering_ms() const noexcept {
        constexpr std::uint64_t kTickMs = 50, kMostMs = 49999998976u;
        constexpr std::uint32_t kMostTicks = 1000000000u;
        if (mantissa_ <= 0) return 0;
        const auto size = static_cast<std::uint64_t>(mantissa_);
        if (exponent_ >= 0) {
            if (exponent_ > 38 || (size << exponent_) >= kMostMs) return kMostTicks;
            return static_cast<std::uint32_t>(((size << exponent_) + kTickMs - 1) / kTickMs);
        }
        if (exponent_ <= -kBits) return 1;   // under a millisecond
        const std::uint64_t per_tick = kTickMs << -exponent_;
        return static_cast<std::uint32_t>((size + per_tick - 1) / per_tick);
    }

    // The IEEE 754 bit pattern, as the saves have always held these numbers.
    std::uint32_t bits() const noexcept {
        if (mantissa_ == 0) return 0;
        const auto size = static_cast<std::uint32_t>(magnitude(mantissa_));
        return (mantissa_ < 0 ? 0x80000000u : 0u) |
               (static_cast<std::uint32_t>(exponent_ + kBias) << (kBits - 1)) | (size & (kHidden - 1));
    }
    // Nothing for an infinity, a NaN or a subnormal, which no Single is.
    static std::optional<Single> from_bits(std::uint32_t bits) noexcept {
        const std::uint32_t biased = (bits >> (kBits - 1)) & 0xFFu;
        if ((bits & 0x7FFFFFFFu) == 0) return Single();
        if (biased == 0 || biased == 0xFFu) return std::nullopt;
        Single result;
        const auto size = static_cast<std::int32_t>((bits & (kHidden - 1)) | kHidden);
        result.mantissa_ = (bits & 0x80000000u) != 0 ? -size : size;
        result.exponent_ = static_cast<std::int32_t>(biased) - kBias;
        return result;
    }

private:
    static constexpr int kBits = 24;                                   // of mantissa, the leading one included
    static constexpr std::uint32_t kHidden = 1u << (kBits - 1);        // that leading one
    static constexpr int kBias = 127 + kBits - 1;                      // exponent_ to the stored exponent

    static std::uint64_t magnitude(std::int64_t value) noexcept {
        return value < 0 ? static_cast<std::uint64_t>(0) - static_cast<std::uint64_t>(value) : static_cast<std::uint64_t>(value);
    }
    // (size + a little if `more`) * 2^exponent, rounded to a full mantissa. `more` says something
    // was already left off below size, which can only matter when size has bits to spare.
    static Single rounded(bool negative, std::uint64_t size, int exponent, bool more) noexcept {
        Single result;
        if (size == 0) return result;
        int width = 0;
        for (std::uint64_t rest = size; rest != 0; rest >>= 1) ++width;
        if (width > kBits) {
            const int drop = width - kBits;
            const std::uint64_t lost = size & ((std::uint64_t{1} << drop) - 1), half = std::uint64_t{1} << (drop - 1);
            size >>= drop;
            exponent += drop;
            if (lost > half || (lost == half && (more || (size & 1) != 0))) ++size;
            if (size == (std::uint64_t{1} << kBits)) {
                size >>= 1;
                ++exponent;
            }
        } else {
            size <<= kBits - width;
            exponent -= kBits - width;
        }
        result.mantissa_ = negative ? -static_cast<std::int32_t>(size) : static_cast<std::int32_t>(size);
        result.exponent_ = exponent;
        return result;
    }

    std::int32_t mantissa_ = 0;   // 0, or 2^23 <= |mantissa_| < 2^24
    std::int32_t exponent_ = 0;   // the value is mantissa_ * 2^exponent_; 0 when it is zero
};

} // namespace rts::legacy
