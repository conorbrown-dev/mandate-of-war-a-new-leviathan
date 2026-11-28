// The numbers of the data files (content/json/decimal.hpp): read from their decimal text in whole
// numbers, and turned into the rules' types exactly as they were while the parser read floating point.
//
// The pinned figures were printed by that old conversion (std::stod and its roundings) before it was
// deleted.

#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>

#include "content/json/decimal.hpp"
#include "content/json/json_parser.hpp"
#include "fx.hpp"
#include "simulation/number_types.hpp"
#include "test_framework.hpp"

using rts::data::Number;

namespace {

void verify(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

Number read(const std::string& text) {
    const auto number = Number::parse(text);
    verify(number.has_value(), "'" + text.substr(0, 60) + "' is a number");
    return *number;
}

struct Pin {
    const char* text;
    std::int64_t fixed;    // raw, through single precision
    std::int64_t amount;   // raw millionths, not through single precision
    std::uint32_t angle;   // raw, as radians
};

constexpr std::int64_t kMost = INT64_MAX;

constexpr Pin kPins[] = {
    {"0", 0, 0, 0x00000000u},
    {"-0", 0, 0, 0x00000000u},
    // A length goes through single precision: the nearest 1/65536 to 1000.1 itself is 65542554.
    {"1000.1", 65542552, 1000100000, 0x2BBD2237u},
    {"-1000.1", -65542552, -1000100000, 0xD442DDC9u},
    // An amount does not: through single precision 77.6 would be 77599998 millionths.
    {"77.6", 5085594, 77600000, 0x59B55816u},
    {"2.2", 144179, 2200000, 0x59A2D537u},
    {"1.8", 117965, 1800000, 0x4956AE37u},
    {"0.1", 6554, 100000, 0x041309B1u},
    {"6.5", 425984, 6500000, 0x08D57593u},
    {"100.25", 6569984, 100250000, 0xF48D6DFDu},
    {"3.141592653589793", 205887, 3141593, 0x8000003Cu},
    {"-1.5707963", -102944, -1570796, 0xC0000034u},
    // Single precision: halfway between two singles goes to the even one.
    {"16777217", 1099511627776, 16777217000000, 0xDB939106u},
    {"16777217.0000000001", 1099511627776, 16777217000000, 0xDB939106u},
    {"33554435", 2199023517696, 33554435000000, 0x5A20A57Cu},
    // Halves of 1/65536 and of a millionth go away from zero.
    {"0.00000762939453125", 1, 8, 0x0000145Fu},
    {"-0.00000762939453125", -1, -8, 0xFFFFEBA1u},
    {"0.000007629394531249", 1, 8, 0x0000145Fu},
    {"1.0000005", 65536, 1000001, 0x28BE6222u},
    {"0.0000005", 0, 1, 0x00000156u},
    {"-0.0000005", 0, -1, 0xFFFFFEAAu},
    {"0.0000015", 0, 2, 0x00000401u},
    // More than seventeen digits: the figure is the nearest binary64 to the text, so this one is
    // half a millionth, as it always was, though the text is a hair under.
    {"0.00000049999999999999999999", 0, 1, 0x00000156u},
    {"0.0000004999999", 0, 0, 0x00000156u},
    // The ways of writing a number that the parser has always taken.
    {"1.5e1", 983040, 15000000, 0x6327ACDEu},
    {"2.5E+2", 16384000, 250000000, 0xC9EA966Eu},
    {"1e", 65536, 1000000, 0x28BE60DCu},   // a bare exponent mark counts for nothing
    {"1.", 65536, 1000000, 0x28BE60DCu},
    {"-.5", -32768, -500000, 0xEBA0CF92u},
    {"00012", 786432, 12000000, 0xE8EC8A4Bu},
    {"0e999999999999", 0, 0, 0x00000000u},
    // Tiny figures are zero; huge ones stop at the ends.
    {"1e-310", 0, 0, 0x00000000u},
    {"4.9e-324", 0, 0, 0x00000000u},
    {"1e39", kMost, kMost, 0x00000000u},
    {"-1e39", -kMost, -kMost, 0x00000000u},
    {"1e300", kMost, kMost, 0x00000000u},
    {"-1e300", -kMost, -kMost, 0x00000000u},
    {"3.4028235e38", kMost, kMost, 0x00000000u},
    {"3.4028236e38", kMost, kMost, 0x00000000u},
    {"9000000000000", 589824010468982784, kMost, 0x1AF00000u},
    {"-9000000000000", -589824010468982784, -kMost, 0xE5100000u},
    // Past 2^52 millionths an odd count takes the next even one, as binary64 added the half.
    {"4503599627.370497", 295147904434176, 4503599627370498, 0x97D97200u},
};

}  // namespace

TEST(data_numbers_convert_to_the_pinned_whole_numbers) {
    for (const Pin& pin : kPins) {
        const Number number = read(pin.text);
        const std::string name = std::string("'") + pin.text + "'";
        verify(number.fixed_through_single().raw() == pin.fixed,
               name + " as a length is " + std::to_string(number.fixed_through_single().raw()));
        verify(number.amount().raw() == pin.amount, name + " as an amount is " + std::to_string(number.amount().raw()));
        verify(number.angle_through_single().turn32 == pin.angle,
               name + " as an angle is " + std::to_string(number.angle_through_single().turn32));
    }
}

TEST(data_numbers_that_cannot_be_read_are_refused) {
    for (const char* text : {"", "-", ".", "-.", "e5", "-e5", ".e1", "+1", " 1", "1 ", "1x", "1.2.3", "--1", "1e5x",
                             "inf", "-inf", "nan", "0x1",
                             // too large for binary64
                             "1e309", "1e400", "-1e400", "1.7976931348623159e308", "1e999999999999999999999",
                             // not zero, but it would read as zero
                             "1e-400", "-1e-400", "2e-324", "2.4703282292062327e-324", "1e-999999999999999999999"}) {
        verify(!Number::parse(text).has_value(), std::string("'") + text + "' is refused");
    }
    // The last figures this side of both ends.
    verify(read("1.7976931348623157e308").bits() == 0x7FEFFFFFFFFFFFFFull, "the largest binary64");
    verify(read("2.4703282292062328e-324").bits() == 1, "the smallest, from just over halfway to it");
    verify(read(std::string(900, '9') + "e-600") == read("1e300"), "a long run of digits");
    verify(read("0." + std::string(1000, '0') + "123e1001") == read("1.23"), "a long run of zeros");
}

TEST(data_numbers_are_the_nearest_binary64_to_their_text) {
    // The compiler reads these literals itself.
    const auto same = [](const char* text, decltype(1.0) literal) {
        verify(read(text).bits() == std::bit_cast<std::uint64_t>(literal), std::string("'") + text + "'");
    };
    same("-0", -0.0);
    same("-0.0", -0.0);
    same("0.1", 0.1);
    same("77.6", 77.6);
    same("1000.1", 1000.1);
    same("0.3", 0.3);
    same("-123456.789012", -123456.789012);
    same("6.02214076e23", 6.02214076e23);
    same("2.2250738585072014e-308", 2.2250738585072014e-308);
    same("9007199254740993", 9007199254740993.0);
    same("123456789012345678901234567890", 123456789012345678901234567890.0);
    // Exactly halfway goes to the even neighbour; anything past halfway, however far along, goes up.
    const std::string halfway = "1.00000000000000011102230246251565404236316680908203125";
    verify(read(halfway).bits() == 0x3FF0000000000000ull, "halfway");
    verify(read(halfway + std::string(900, '0')).bits() == 0x3FF0000000000000ull, "halfway, with zeros after it");
    verify(read(halfway + std::string(900, '0') + "1").bits() == 0x3FF0000000000001ull, "just past halfway");
}

TEST(data_numbers_compare_and_cut_as_numbers) {
    verify(read("-0") == read("0") && read("-0") == Number::whole(0), "minus zero is zero");
    verify(read("254.5") > Number::whole(254) && read("254.5") < Number::whole(255), "between whole numbers");
    verify(read("-2") < read("-1.5") && read("-1.5") < read("0") && read("0") < read("1e-300"), "order");
    verify(read("255.0000000000000000001") == Number::whole(255), "a hair past 255 is 255 in binary64, as before");
    verify(read("0.4999999999999999999999") == read("0.5"), "and a hair short of a half is a half");
    verify(read("255").is_whole() && read("-3.000").is_whole() && read("1e20").is_whole() && read("-0").is_whole(), "whole");
    verify(!read("254.5").is_whole() && !read("1e-300").is_whole() && !read("-0.25").is_whole(), "not whole");
    verify(read("254.9").toward_zero() == 254 && read("-254.9").toward_zero() == -254 && read("0.9").toward_zero() == 0 &&
               read("1e-300").toward_zero() == 0,
           "the fraction is cut off");
    verify(read("1e30").toward_zero() == INT64_MAX && read("-1e30").toward_zero() == INT64_MIN, "stops at the ends");
    verify(read("1").finite_as_single() && read("3.4028235e38").finite_as_single() && !read("1e300").finite_as_single() &&
               !read("3.4028236e38").finite_as_single(),
           "a figure single precision cannot hold");
    verify(Number::whole(-7) == read("-7") && Number::whole(9007199254740993) == read("9007199254740992"), "from whole");
}

TEST(data_numbers_keep_lengths_amounts_and_angles_apart) {
    using rts::Fixed;
    verify(read("0.0").fixed_through_single().raw() == 0 && read("1.0").fixed_through_single().raw() == 65536 &&
               read("-1.0").fixed_through_single().raw() == -65536, "whole numbers");
    verify(read("0.5").fixed_through_single().raw() == 32768 && read("-0.25").fixed_through_single().raw() == -16384,
           "binary fractions are exact");
    // 1/131072 is exactly half a raw step: halves round away from zero, both ways.
    verify(read("0.00000762939453125").fixed_through_single().raw() == 1 &&
               read("-0.00000762939453125").fixed_through_single().raw() == -1, "halves round away from zero");
    verify(read("0.000003814697265625").fixed_through_single().raw() == 0, "a quarter step rounds to nothing");
    // Through single precision first: 1000.1 is 1000.09997558... there, 1 raw step under the decimal.
    const auto direct = 1000.1 * 65536.0 + 0.5;
    verify(read("1000.1").fixed_through_single().raw() == 65542552 && static_cast<std::int64_t>(direct) == 65542554,
           "single precision decides the last place");
    verify(read("1e30").fixed_through_single() == Fixed::max() && read("-1e30").fixed_through_single() == Fixed::min(),
           "huge values saturate");
    for (const char* text : {"0", "1", "-3.5", "12345", "0.015625", "-20000"}) {
        verify(fl(read(text).fixed_through_single()) == std::strtof(text, nullptr), "values on the 1/65536 grid survive");
    }
    verify(read("77.6").amount().raw() == 77600000, "an amount never passes through single precision");
    verify(read("0.0000005").amount().raw() == 1 && read("-0.0000005").amount().raw() == -1, "halves go away from zero");
    verify(read("1.0e300").amount() == rts::Amount::max() && read("-1.0e300").amount() == rts::Amount::min(),
           "the ends stop");
    // A test's own radians are single precision already, so the two must agree to the bit.
    for (const char* text : {"0", "2.2", "-2.2", "0.5", "3.14159265", "-9", "100"}) {
        verify(read(text).angle_through_single() == fx_angle(std::strtof(text, nullptr)), "a heading");
    }
    verify(read("2.2000000001").angle_through_single() == fx_angle(2.2f), "through single precision");
}

// A figure of up to 19 digits is read the short way and a longer one the long way: zeros after the
// last digit move a figure from the one to the other without changing it.
TEST(data_numbers_read_the_same_the_short_way_and_the_long_way) {
    std::uint64_t state = 0x2545F4914F6CDD1Dull;
    const auto draw = [&state](std::uint64_t below) {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return (state >> 24) % below;
    };
    for (int round = 0; round < 20000; ++round) {
        const std::uint64_t length = 1 + draw(19), point = draw(length + 1);
        std::string text = draw(4) == 0 ? "-" : "";
        for (std::uint64_t i = 0; i < length; ++i) {
            if (i == point) text += '.';
            text += static_cast<char>('0' + (i == 0 ? 1 + draw(9) : draw(10)));
        }
        if (point == length) text += '.';
        const std::string exponent = draw(3) == 0 ? "e" + std::to_string(static_cast<int>(draw(37)) - 18) : "";
        const Number short_way = read(text + exponent);
        verify(short_way == read(text + std::string(25, '0') + exponent), text + exponent + ": the two ways differ");
        verify(short_way.bits() == std::bit_cast<std::uint64_t>(std::strtod((text + exponent).c_str(), nullptr)),
               text + exponent + ": not the nearest binary64");
    }
}

// The same roundings made by the compiler's own floating point, for many figures a data file might hold.
TEST(data_numbers_agree_with_floating_point_on_random_decimals) {
    std::uint64_t state = 0x9E3779B97F4A7C15ull;
    const auto draw = [&state](std::uint64_t below) {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return (state >> 24) % below;
    };
    for (int round = 0; round < 20000; ++round) {
        // Up to eight digits, a point, and up to nine more.
        std::string text = draw(4) == 0 ? "-" : "";
        for (std::uint64_t i = 0, n = 1 + draw(8); i < n; ++i) text += static_cast<char>('0' + draw(10));
        if (const std::uint64_t places = draw(10); places != 0) {
            text += '.';
            for (std::uint64_t i = 0; i < places; ++i) text += static_cast<char>('0' + draw(10));
        }
        const Number number = read(text);
        const auto value = std::strtod(text.c_str(), nullptr);
        verify(number.bits() == std::bit_cast<std::uint64_t>(value), text + ": bits");
        const auto scaled_single = static_cast<float>(value) * 65536.0;
        verify(number.fixed_through_single().raw() == std::llround(scaled_single), text + ": length");
        const auto millionths = value * 1.0e6;
        const auto lifted = std::fabs(millionths) + 0.5;
        const auto count = static_cast<std::int64_t>(lifted);
        verify(number.amount().raw() == (millionths < 0 ? -count : count), text + ": amount");
    }
}

TEST(a_data_file_may_space_its_colons_and_commas_as_json_allows) {
    const auto spaced = rts::data::JsonParser::parse("{ \"a\" : 1 ,\r\n\t\"b\"\n:\t[ 2 , 3 ] }");
    if (!spaced || !spaced->get("a") || !spaced->get("b") || spaced->get("b")->array_size() != 2) {
        throw std::runtime_error("white space before a colon is JSON, and is read");
    }
}
