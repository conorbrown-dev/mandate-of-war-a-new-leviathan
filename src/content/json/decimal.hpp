#pragma once

// A number from a data file, read from its decimal text with whole-number arithmetic only, so that no
// locale, standard library or machine can change what the rules are given.
//
// It is held as the bit pattern of the IEEE-754 binary64 nearest to the text, halves to even, and the
// conversions to the simulation's types round the way they always have. Those roundings were first
// made in floating point, and they decide the last place of shipped figures, so each is reproduced
// here step by step:
//   lengths, speeds and angles: the binary64, then the nearest single (halves to even), then the
//     nearest 1/65536 (halves away from zero). 1000.1 gives 65542552 / 65536, not 65542554;
//   money, health, stores and rates: the binary64 times a million, rounded to binary64, then the
//     nearest whole number (a half added and the fraction cut off). Never through single precision.

#include <compare>
#include <cstdint>
#include <optional>
#include <string_view>

#include "mow/sim/amount.hpp"
#include "mow/sim/fixed.hpp"
#include "mow/sim/trig.hpp"

namespace rts::data {

class Number {
public:
    constexpr Number() = default;   // zero

    // Reads the whole text: an optional '-', digits with at most one point among them (at least one
    // digit), then optionally 'e' or 'E', a sign and digits. An exponent mark with no digits after it
    // counts for nothing. Nothing for any other text, for a figure too large for binary64, and for a
    // figure that is not zero but so small that it reads as zero.
    static std::optional<Number> parse(std::string_view text);
    static Number whole(std::int64_t value);   // the nearest binary64

    std::uint64_t bits() const { return bits_; }
    // The same binary64 as a C++ value, bit for bit, for content that still works in floating point
    // (the map scale, the map editor, generated mod units).
    double to_double() const;

    // By value; minus zero equals zero.
    friend bool operator==(Number a, Number b) { return a.order() == b.order(); }
    friend std::strong_ordering operator<=>(Number a, Number b) { return a.order() <=> b.order(); }

    bool is_whole() const;              // it has no fraction
    std::int64_t toward_zero() const;   // the fraction cut off; stops at the ends of 64 bits
    bool finite_as_single() const;      // still a number once single precision holds it

    // A length, speed or other figure of geometry. Stops at the ends of Fixed.
    mow::sim::Fixed fixed_through_single() const;
    // A figure for money, health, stores or a rate: whole millionths, exact for up to six decimals of
    // an ordinary size. Stops at the ends of Amount.
    mow::sim::Amount amount() const;
    // An angle in radians, as single precision holds it, to the binary angle the trig tables use:
    // 2^32 is one turn and any number of whole turns wraps to the same angle. Zero for a figure
    // single precision cannot hold.
    mow::sim::Angle angle_through_single() const;

private:
    static constexpr Number from_bits(std::uint64_t bits) {
        Number number;
        number.bits_ = bits;
        return number;
    }
    std::int64_t order() const {
        const auto magnitude = static_cast<std::int64_t>(bits_ & 0x7FFFFFFFFFFFFFFFull);
        return (bits_ >> 63) != 0 ? -magnitude : magnitude;
    }

    std::uint64_t bits_ = 0;
};

}  // namespace rts::data
