#include "content/json/decimal.hpp"

#include <array>
#include <bit>
#include <vector>

namespace rts::data {

namespace {

// A whole number of any size, only as much of one as reading a decimal needs.
class Big {
public:
    Big() = default;
    explicit Big(std::uint64_t value) {
        for (; value != 0; value >>= 32) limbs_.push_back(static_cast<std::uint32_t>(value));
    }
    bool zero() const { return limbs_.empty(); }
    int bit_length() const {
        return zero() ? 0 : static_cast<int>(limbs_.size() - 1) * 32 + static_cast<int>(std::bit_width(limbs_.back()));
    }
    void multiply_add(std::uint32_t factor, std::uint32_t addend) {
        std::uint64_t carry = addend;
        for (auto& limb : limbs_) {
            carry += static_cast<std::uint64_t>(limb) * factor;
            limb = static_cast<std::uint32_t>(carry);
            carry >>= 32;
        }
        if (carry != 0) limbs_.push_back(static_cast<std::uint32_t>(carry));
        trim();
    }
    Big shifted_left(int places) const {
        Big result;
        if (zero()) return result;
        result.limbs_.assign(static_cast<std::size_t>(places / 32), 0u);
        const int bits = places % 32;
        std::uint32_t carry = 0;
        for (const std::uint32_t limb : limbs_) {
            result.limbs_.push_back((limb << bits) | carry);
            carry = bits == 0 ? 0u : limb >> (32 - bits);
        }
        if (carry != 0) result.limbs_.push_back(carry);
        return result;
    }
    bool at_least(const Big& other) const {
        if (limbs_.size() != other.limbs_.size()) return limbs_.size() > other.limbs_.size();
        for (std::size_t i = limbs_.size(); i-- > 0;) {
            if (limbs_[i] != other.limbs_[i]) return limbs_[i] > other.limbs_[i];
        }
        return true;
    }
    // other must not be the larger.
    void subtract(const Big& other) {
        std::uint64_t borrow = 0;
        for (std::size_t i = 0; i < limbs_.size(); ++i) {
            const std::uint64_t take = (i < other.limbs_.size() ? other.limbs_[i] : 0u) + borrow;
            borrow = limbs_[i] < take ? 1u : 0u;
            limbs_[i] = static_cast<std::uint32_t>(limbs_[i] - take);
        }
        trim();
    }
    // The top 62 bits (or all of them), the places dropped, and whether anything dropped was not zero.
    std::uint64_t top(int& dropped, bool& sticky) const {
        const int length = bit_length();
        dropped = length > 62 ? length - 62 : 0;
        std::uint64_t result = 0;
        for (int bit = length - 1; bit >= 0; --bit) {
            const std::uint64_t set = (limbs_[static_cast<std::size_t>(bit / 32)] >> (bit % 32)) & 1u;
            if (bit >= dropped) result = (result << 1) | set;
            else sticky = sticky || set != 0;
        }
        return result;
    }

private:
    void trim() {
        while (!limbs_.empty() && limbs_.back() == 0) limbs_.pop_back();
    }
    std::vector<std::uint32_t> limbs_;
};

// mantissa x 2^exponent.
struct Binary {
    std::uint64_t mantissa = 0;
    int exponent = 0;
};

// The value (quotient + a little, when sticky) x 2^exponent, rounded to `precision` bits, halves to
// even, with no place below 2^lowest.
Binary rounded(std::uint64_t quotient, bool sticky, int exponent, int precision, int lowest) {
    if (quotient == 0) return {0, lowest};
    int last = exponent + static_cast<int>(std::bit_width(quotient)) - precision;
    if (last < lowest) last = lowest;
    const int drop = last - exponent;
    if (drop <= 0) return {quotient << -drop, last};   // exact: nothing is cut off
    if (drop > 64) return {0, last};
    const std::uint64_t kept = drop == 64 ? 0 : quotient >> drop;
    const std::uint64_t rest = drop == 64 ? quotient : quotient & ((1ull << drop) - 1);
    const std::uint64_t half = 1ull << (drop - 1);
    const bool up = rest > half || (rest == half && (sticky || (kept & 1) != 0));
    Binary result{kept + (up ? 1u : 0u), last};
    if (result.mantissa == (1ull << precision)) {
        result.mantissa >>= 1;
        ++result.exponent;
    }
    return result;
}

constexpr int kDoubleBits = 53, kDoubleLowest = -1074;
constexpr int kSingleBits = 24, kSingleLowest = -149;

Binary rounded_double(const Big& value, int exponent) {
    int dropped = 0;
    bool sticky = false;
    const std::uint64_t top = value.top(dropped, sticky);
    return rounded(top, sticky, exponent + dropped, kDoubleBits, kDoubleLowest);
}

Binary unpacked(std::uint64_t bits) {
    const int biased = static_cast<int>((bits >> 52) & 0x7FF);
    const std::uint64_t fraction = bits & ((1ull << 52) - 1);
    if (biased == 0) return {fraction, kDoubleLowest};
    return {fraction | (1ull << 52), biased - 1075};
}

// The binary64 bit pattern of a rounded value without its sign; nothing if it is too large.
std::optional<std::uint64_t> packed(Binary value) {
    if (value.mantissa < (1ull << 52)) return value.mantissa;   // zero, or below the normal range
    const int biased = value.exponent + 1075;
    if (biased >= 2047) return std::nullopt;
    return (static_cast<std::uint64_t>(biased) << 52) | (value.mantissa - (1ull << 52));
}

// The nearest single to a binary64 value; nothing where it would be an infinity.
std::optional<Binary> single_of(std::uint64_t bits) {
    const Binary full = unpacked(bits);
    const Binary single = rounded(full.mantissa, false, full.exponent, kSingleBits, kSingleLowest);
    if (single.mantissa != 0 && single.exponent + static_cast<int>(std::bit_width(single.mantissa)) > 128) return std::nullopt;
    return single;
}

// A binary64 value of zero or more, with a half added (rounded to binary64) and the fraction cut off.
// For values below 9.0e18 only.
std::uint64_t half_added_and_cut(Binary value) {
    if (value.mantissa == 0) return 0;
    if (value.exponent > 0) {
        // The half is far below the last place of a full mantissa; a short one holds it exactly.
        return value.mantissa << value.exponent;
    }
    if (value.exponent < -62) return 0;   // less than a thousandth, even with a full mantissa
    const std::uint64_t sum = value.exponent == 0 ? value.mantissa * 2 + 1
                                                  : value.mantissa + (1ull << (-value.exponent - 1));
    const int exponent = value.exponent == 0 ? -1 : value.exponent;
    const Binary result = rounded(sum, false, exponent, kDoubleBits, kDoubleLowest);
    return result.exponent >= 0 ? result.mantissa << result.exponent : result.mantissa >> -result.exponent;
}

// A scaled figure as a whole count: halves away from zero, stopping at the ends of 64 bits.
std::int64_t whole_count(bool negative, Binary scaled) {
    constexpr std::uint64_t kStop = 9000000000000000000ull;   // 9.0e18, which binary64 holds exactly
    const int length = static_cast<int>(std::bit_width(scaled.mantissa));
    const bool past = scaled.mantissa != 0 && scaled.exponent >= 0 &&
                      (length + scaled.exponent > 63 || (scaled.mantissa << scaled.exponent) >= kStop);
    const std::int64_t size = past ? INT64_MAX : static_cast<std::int64_t>(half_added_and_cut(scaled));
    return negative ? -size : size;
}

bool is_digit(char c) { return c >= '0' && c <= '9'; }

// No binary64, nor any point halfway between two of them, needs more significant digits than this to
// be told apart; any beyond it only matter by not all being zero.
constexpr std::size_t kMostDigits = 800;

// The figure digits x 10^power rounded to binary64, for what data files nearly always hold: up to 19
// significant digits and a power of ten that 64 bits can hold. It takes no memory, which matters for
// a heightfield's hundred thousand samples; anything else goes the long way, to the same answer.
std::optional<Binary> short_figure(const std::uint8_t* digits, std::size_t count, std::int64_t power) {
    if (count > 19 || power < -18 || power > 18) return std::nullopt;
    std::uint64_t figure = 0;
    for (std::size_t i = 0; i < count; ++i) figure = figure * 10 + digits[i];
    std::uint64_t scale = 1;
    for (std::int64_t i = 0; i < (power < 0 ? -power : power); ++i) scale *= 10;
    if (power >= 0) {
        if (figure > UINT64_MAX / scale) return std::nullopt;
        return rounded(figure * scale, false, 0, kDoubleBits, kDoubleLowest);
    }
    // Divide, then carry on past the point a bit at a time until there are 55 bits. The remainder is
    // under 10^18, so doubling it cannot overflow.
    std::uint64_t quotient = figure / scale;
    std::uint64_t rest = figure % scale;
    int exponent = 0;
    while (quotient < (1ull << 54)) {
        rest <<= 1;
        const bool one = rest >= scale;
        if (one) rest -= scale;
        quotient = (quotient << 1) | (one ? 1u : 0u);
        --exponent;
    }
    return rounded(quotient, rest != 0, exponent, kDoubleBits, kDoubleLowest);
}

}  // namespace

std::optional<Number> Number::parse(std::string_view text) {
    std::size_t at = 0;
    const bool negative = at < text.size() && text[at] == '-';
    if (negative) ++at;

    // The figure is the first `count` of digits x 10^power.
    std::array<std::uint8_t, kMostDigits + 1> digits;
    std::size_t count = 0;
    std::int64_t power = 0;
    bool any = false, dropped = false, point = false;
    for (; at < text.size(); ++at) {
        const char c = text[at];
        if (c == '.' && !point) {
            point = true;
            continue;
        }
        if (!is_digit(c)) break;
        any = true;
        const auto digit = static_cast<std::uint8_t>(c - '0');
        if (count == 0 && digit == 0) {
            if (point) --power;
        } else if (count < kMostDigits) {
            digits[count++] = digit;
            if (point) --power;
        } else {
            dropped = dropped || digit != 0;
            if (!point) ++power;
        }
    }
    if (!any) return std::nullopt;
    if (at < text.size() && (text[at] == 'e' || text[at] == 'E')) {
        ++at;
        const bool down = at < text.size() && text[at] == '-';
        if (at < text.size() && (text[at] == '+' || text[at] == '-')) ++at;
        std::int64_t written = 0;
        for (; at < text.size() && is_digit(text[at]); ++at) {
            if (written < 1000000000000ll) written = written * 10 + (text[at] - '0');
        }
        power += down ? -written : written;
    }
    if (at != text.size()) return std::nullopt;

    const std::uint64_t sign = negative ? 1ull << 63 : 0;
    if (count == 0) return from_bits(sign);
    if (dropped) {
        digits[count++] = 1;
        --power;
    }
    // A short figure is never too large for binary64 and, not being zero, never reads as zero.
    if (const auto value = short_figure(digits.data(), count, power)) return from_bits(sign | packed(*value).value_or(0));

    // The figure is at least 10^(places - 1) and less than 10^places.
    const std::int64_t places = static_cast<std::int64_t>(count) + power;
    if (places > 309) return std::nullopt;     // beyond the largest binary64
    if (places < -324) return std::nullopt;    // reads as zero

    Big top;
    for (std::size_t i = 0; i < count; ++i) top.multiply_add(10, digits[i]);
    Big bottom(1);
    for (std::int64_t i = 0; i < power; ++i) top.multiply_add(10, 0);
    for (std::int64_t i = power; i < 0; ++i) bottom.multiply_add(10, 0);

    // Scale so that top / bottom has 55 or 56 bits, then take the quotient a bit at a time.
    const int shift = 55 - (top.bit_length() - bottom.bit_length());
    if (shift >= 0) top = top.shifted_left(shift);
    else bottom = bottom.shifted_left(-shift);
    std::uint64_t quotient = 0;
    for (int bit = 56; bit >= 0; --bit) {
        const Big part = bottom.shifted_left(bit);
        if (top.at_least(part)) {
            top.subtract(part);
            quotient |= 1ull << bit;
        }
    }
    const Binary value = rounded(quotient, !top.zero(), -shift, kDoubleBits, kDoubleLowest);
    const auto magnitude = packed(value);
    if (!magnitude || *magnitude == 0) return std::nullopt;
    return from_bits(sign | *magnitude);
}

Number Number::whole(std::int64_t value) {
    const std::uint64_t size = value < 0 ? 0u - static_cast<std::uint64_t>(value) : static_cast<std::uint64_t>(value);
    // Never too large and never below the normal range, so it always packs.
    const std::uint64_t magnitude = packed(rounded(size, false, 0, kDoubleBits, kDoubleLowest)).value_or(0);
    return from_bits((value < 0 ? 1ull << 63 : 0) | magnitude);
}

double Number::to_double() const { return std::bit_cast<double>(bits_); }

bool Number::is_whole() const {
    const Binary value = unpacked(bits_);
    if (value.mantissa == 0 || value.exponent >= 0) return true;
    if (value.exponent <= -64) return false;
    return (value.mantissa & ((1ull << -value.exponent) - 1)) == 0;
}

std::int64_t Number::toward_zero() const {
    const Binary value = unpacked(bits_);
    std::uint64_t size = 0;
    if (value.exponent >= 0) {
        if (value.mantissa != 0 && static_cast<int>(std::bit_width(value.mantissa)) + value.exponent > 63) {
            return (bits_ >> 63) != 0 ? INT64_MIN : INT64_MAX;
        }
        size = value.mantissa == 0 ? 0 : value.mantissa << value.exponent;
    } else if (value.exponent > -64) {
        size = value.mantissa >> -value.exponent;
    }
    const auto whole_part = static_cast<std::int64_t>(size);
    return (bits_ >> 63) != 0 ? -whole_part : whole_part;
}

bool Number::finite_as_single() const { return single_of(bits_).has_value(); }

mow::sim::Fixed Number::fixed_through_single() const {
    const bool negative = (bits_ >> 63) != 0;
    const auto single = single_of(bits_);
    if (!single) return mow::sim::Fixed::from_raw(negative ? -INT64_MAX : INT64_MAX);
    return mow::sim::Fixed::from_raw(whole_count(negative, {single->mantissa, single->exponent + 16}));
}

mow::sim::Amount Number::amount() const {
    const Binary value = unpacked(bits_);
    Big product(value.mantissa);
    product.multiply_add(1000000, 0);
    const Binary scaled = rounded_double(product, value.exponent);
    return mow::sim::Amount::from_raw(whole_count((bits_ >> 63) != 0, scaled));
}

mow::sim::Angle Number::angle_through_single() const {
    const auto single = single_of(bits_);
    if (!single || single->mantissa == 0) return mow::sim::Angle::zero();
    // Turns: the single times 1 / (2 pi) as binary64 holds that (bit pattern 0x3FC45F306DC9C883).
    const Binary per_turn = unpacked(0x3FC45F306DC9C883ull);
    Big product(per_turn.mantissa);
    product.multiply_add(static_cast<std::uint32_t>(single->mantissa), 0);
    const Binary turns = rounded_double(product, single->exponent + per_turn.exponent);
    if (turns.mantissa == 0 || turns.exponent >= 0) return mow::sim::Angle::zero();   // whole turns
    // The fraction of a turn past the whole turn below, in [0, 1].
    const int places = -turns.exponent;
    const std::uint64_t below_point = places >= 64 ? turns.mantissa : turns.mantissa & ((1ull << places) - 1);
    Binary fraction{below_point, turns.exponent};
    if ((bits_ >> 63) != 0 && below_point != 0) {
        Big rest = Big(1).shifted_left(places);
        rest.subtract(Big(below_point));
        fraction = rounded_double(rest, turns.exponent);
    }
    const std::uint64_t raw = half_added_and_cut({fraction.mantissa, fraction.exponent + 32});
    return mow::sim::Angle::from_raw(static_cast<std::uint32_t>(raw));
}

}  // namespace rts::data
