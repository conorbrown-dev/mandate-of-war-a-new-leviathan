// rts::legacy::Single against the compiler's own single precision, which it stands in for.

#include <bit>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>

#include "edge/numbers.hpp"
#include "simulation/number_types.hpp"
#include "simulation/legacy_single.hpp"
#include "test_framework.hpp"
#include "fx.hpp"

using rts::legacy::Single;

namespace {

uint32_t bits_of(float value) { return value == 0.0f ? 0u : std::bit_cast<uint32_t>(value); }

void same(Single got, float expected, const char* what, int round) {
    if (got.bits() != bits_of(expected)) {
        throw std::runtime_error(std::string(what) + " differs in round " + std::to_string(round) + ": " +
                                 std::to_string(got.bits()) + " for " + std::to_string(bits_of(expected)));
    }
}

// A repeatable stream of 32-bit draws.
struct Draws {
    uint64_t state = 0x853c49e6748fea9bULL;
    uint32_t next() {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        return static_cast<uint32_t>(state >> 32);
    }
    // A single of either sign with a size between 2^-30 and 2^30, every mantissa bit in play.
    float value() {
        const uint32_t drawn = next();
        const uint32_t exponent = 97u + next() % 61u;
        return std::bit_cast<float>((drawn & 0x807FFFFFu) | (exponent << 23));
    }
    // One close in size to `near`, so that sums carry, cancel and tie.
    float beside(float near) {
        const uint32_t bits = std::bit_cast<uint32_t>(near);
        const uint32_t exponent = ((bits >> 23) & 0xFFu) + next() % 7u - 3u;
        return std::bit_cast<float>((next() & 0x807FFFFFu) | ((exponent & 0xFFu) << 23));
    }
};

Single from_float(float value) {
    const auto single = Single::from_bits(std::bit_cast<uint32_t>(value));
    if (!single) throw std::runtime_error("an ordinary number was refused");
    return *single;
}

}  // namespace

TEST(legacy_single_adds_subtracts_multiplies_divides_and_orders_as_single_precision_does) {
    Draws draws;
    for (int round = 0; round < 200000; ++round) {
        const float a = draws.value();
        const float b = round % 2 == 0 ? draws.value() : draws.beside(a);
        const Single x = from_float(a), y = from_float(b);
        same(x, a, "round trip", round);
        const float sum = a + b, difference = a - b, product = a * b;
        same(x + y, sum, "sum", round);
        same(x - y, difference, "difference", round);
        same(x * y, product, "product", round);
        const float quotient = a / b;
        same(x / y, quotient, "quotient", round);
        if ((x < y) != (a < b) || (x == y) != (a == b) || (x > y) != (a > b)) {
            throw std::runtime_error("order differs in round " + std::to_string(round));
        }
    }
}

TEST(legacy_single_rounds_sums_at_the_ties_and_below_powers_of_two) {
    // Every exponent gap that matters, from a power of two and from its neighbours, both ways.
    int round = 0;
    for (const uint32_t mantissa : {0u, 1u, 2u, 0x400000u, 0x7FFFFEu, 0x7FFFFFu}) {
        const float big = std::bit_cast<float>((140u << 23) | mantissa);
        for (uint32_t apart = 0; apart <= 30; ++apart) {
            for (const uint32_t other : {0u, 1u, 0x400000u, 0x7FFFFFu}) {
                for (const uint32_t sign : {0u, 0x80000000u}) {
                    const float little = std::bit_cast<float>(sign | ((140u - apart) << 23) | other);
                    const float up = big + little, down = -big + little;
                    same(from_float(big) + from_float(little), up, "tie", ++round);
                    same(from_float(little) + from_float(-big), down, "tie from below", ++round);
                }
            }
        }
    }
}

TEST(legacy_single_converts_whole_numbers_ratios_and_fixed_values_as_single_precision_does) {
    Draws draws;
    for (int round = 0; round < 100000; ++round) {
        const auto whole = static_cast<int64_t>(static_cast<int32_t>(draws.next())) >> (draws.next() % 24);
        same(Single::from_int(whole), static_cast<float>(whole), "whole number", round);

        // Both parts small enough to be singles already, so the compiler's quotient is the nearest.
        const auto num = static_cast<int32_t>(draws.next() % 0x2000001u) - 0x1000000;
        const auto den = static_cast<int32_t>(draws.next() % (round % 2 == 0 ? 2000u : 0xFFFFFFu)) + 1;
        const float quotient = static_cast<float>(num) / static_cast<float>(den);
        same(Single::from_ratio(num, den), quotient, "ratio", round);

        const auto raw = static_cast<int64_t>((static_cast<uint64_t>(draws.next()) << 32) | draws.next()) >> (20 + draws.next() % 44);
        const auto fixed = mow::sim::Fixed::from_raw(raw);
        same(Single::from_fixed(fixed), fl(fixed), "from Fixed", round);

        const float value = draws.value();
        if (from_float(value).to_fixed() != fx(value)) {
            throw std::runtime_error("to Fixed differs in round " + std::to_string(round));
        }
    }
    same(Single::from_ratio(1, 5), 0.20f, "0.2", 0);
    same(Single::from_ratio(1, 300), 1.0f / 300.0f, "1/300", 0);
    same(Single::from_ratio(1, 10000), 0.0001f, "0.0001", 0);
}

TEST(legacy_single_rounds_up_to_a_whole_number_as_ceil_does) {
    Draws draws;
    const auto check = [](float value, int round) {
        const auto got = from_float(value).ceil_int();
        const auto expected = static_cast<int64_t>(std::ceil(value));
        if (got != expected) {
            throw std::runtime_error("ceil of " + std::to_string(value) + " is " + std::to_string(got) + " in round " +
                                     std::to_string(round));
        }
    };
    for (int round = 0; round < 200000; ++round) check(draws.value(), round);   // sizes up to 2^30
    // Around whole numbers, where a tick is won or lost.
    for (int whole = -3000; whole <= 200000; whole += 7) {
        const float at = static_cast<float>(whole);
        check(at, whole);
        check(std::nextafter(at, 1.0e9f), whole);
        check(std::nextafter(at, -1.0e9f), whole);
    }
    for (const float edge : {0.0f, 0.5f, -0.5f, 1.0e-30f, -1.0e-30f, 8388607.5f, 16777216.0f, 1.0e18f}) check(edge, -1);
}

TEST(legacy_single_counts_a_countdown_in_ticks_as_the_old_code_did) {
    Draws draws;
    const auto check = [](float ms, int round) {
        const uint32_t got = from_float(ms).ticks_covering_ms(), expected = rts::edge::ticks_covering(ms);
        if (got != expected) {
            throw std::runtime_error("round " + std::to_string(round) + ", " + std::to_string(ms) + " ms: " +
                                     std::to_string(got) + " ticks for " + std::to_string(expected));
        }
    };
    // The old count is exact while ticks * 50 is a single: spans of up to nine hours.
    for (int ticks = 0; ticks < 200000; ++ticks) {
        const float on = static_cast<float>(ticks) * 50.0f;
        if (ticks > 0) check(on, ticks);
        check(std::bit_cast<float>(std::bit_cast<uint32_t>(on + 50.0f) - 1), ticks);
        check(std::bit_cast<float>(std::bit_cast<uint32_t>(on + 50.0f) + 1), ticks);
    }
    for (int round = 0; round < 100000; ++round) {
        const float ms = static_cast<float>(draws.next() % 30000000u) / static_cast<float>(1 + draws.next() % 4096u);
        check(ms, round);
    }
    for (const float edge : {0.0f, -1.0f, 0.0001f, 49.999f, 5.0e10f, 6.0e10f, 1.0e30f}) check(edge, -1);
}

TEST(legacy_single_rounds_to_a_whole_number_as_lround_does) {
    Draws draws;
    const auto check = [](float value, int round) {
        const int64_t got = from_float(value).round_int();
        const int64_t expected = std::llround(value);
        if (got != expected) {
            throw std::runtime_error("round " + std::to_string(round) + ", " + std::to_string(value) + " rounds to " +
                                     std::to_string(got) + ", not " + std::to_string(expected));
        }
    };
    // Either side of every half up to a few thousand, where a rounded 1/65536 would tip over.
    for (int whole = 0; whole < 5000; ++whole) {
        const float half = static_cast<float>(whole) + 0.5f;
        for (const float value : {half, std::nextafter(half, 0.0f), std::nextafter(half, 1.0e9f)}) {
            check(value, whole);
            check(-value, whole);
        }
    }
    for (int round = 0; round < 200000; ++round) {
        check(static_cast<float>(draws.next() % 100000000u) / static_cast<float>(1 + draws.next() % 65536u), round);
    }
    for (const float edge : {0.0f, 0.25f, -0.25f, 1.0e-30f, 8388607.5f, 16777216.0f, 1.0e15f}) check(edge, -1);
}

TEST(legacy_single_refuses_bit_patterns_it_cannot_hold) {
    for (const uint32_t bad : {0x7F800000u, 0xFF800000u, 0x7FC00000u, 0x00000001u, 0x007FFFFFu}) {
        if (Single::from_bits(bad)) throw std::runtime_error("an infinity, NaN or subnormal was accepted");
    }
    if (!(Single::from_bits(0x80000000u) == Single())) throw std::runtime_error("negative zero is zero");
}
