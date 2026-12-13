#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "mini_test.hpp"
#include "mow/sim/bytes.hpp"
#include "mow/sim/hash.hpp"
#include "mow/sim/rng.hpp"
#include "mow/sim/ticks.hpp"

using namespace mow::sim;

namespace {
std::vector<std::uint8_t> bytes_of(const std::string& text) { return {text.begin(), text.end()}; }
std::string hex(const Sha256Digest& d) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (const std::uint8_t b : d) {
        out.push_back(digits[b >> 4]);
        out.push_back(digits[b & 15]);
    }
    return out;
}
}  // namespace

MOW_TEST(tick_constants) {
    MOW_CHECK(kTicksPerSecond == 20);
    MOW_CHECK(kTickMilliseconds == 50);
}

MOW_TEST(pcg32_matches_the_reference_sequence) {
    // pcg32_srandom_r(&rng, 42u, 54u) from the PCG reference demo.
    Pcg32 rng(42u, 54u);
    const std::array<std::uint32_t, 6> expected{0xa15c02b7u, 0x7b47f409u, 0xba1d3330u, 0x83d2f293u, 0xbfa4784bu, 0xcbed606eu};
    for (const std::uint32_t value : expected) MOW_CHECK(rng.next() == value);
}

MOW_TEST(pcg32_is_repeatable_restorable_and_unbiased_enough) {
    Pcg32 a(123, 456), b(123, 456);
    for (int i = 0; i < 1000; ++i) MOW_CHECK(a.next() == b.next());
    Pcg32 saved(9, 9);
    for (int i = 0; i < 17; ++i) saved.next();
    Pcg32 restored;
    restored.restore(saved.state(), saved.increment());
    for (int i = 0; i < 100; ++i) MOW_CHECK(saved.next() == restored.next());
    MOW_CHECK(Pcg32(1, 1).bounded(0) == 0);
    Pcg32 dice(2026, 1);
    std::array<int, 6> counts{};
    for (int i = 0; i < 60000; ++i) {
        const std::uint32_t roll = dice.bounded(6);
        MOW_CHECK(roll < 6);
        ++counts[roll];
    }
    for (const int count : counts) MOW_CHECK(count > 9000 && count < 11000);
}

MOW_TEST(byte_writer_is_little_endian_and_reader_round_trips) {
    ByteWriter w;
    w.u32(0x01020304u);
    w.u8(0xAB);
    w.i64(-2);
    w.boolean(true);
    w.u16(0xBEEF);
    MOW_CHECK(w.data()[0] == 4 && w.data()[1] == 3 && w.data()[2] == 2 && w.data()[3] == 1);
    ByteReader r(w.data());
    MOW_CHECK(r.u32() == 0x01020304u);
    MOW_CHECK(r.u8() == 0xAB);
    MOW_CHECK(r.i64() == -2);
    MOW_CHECK(r.boolean());
    MOW_CHECK(r.u16() == 0xBEEF);
    MOW_CHECK(r.ok() && r.remaining() == 0);
    MOW_CHECK(r.u32() == 0);  // reading past the end fails safely and keeps failing
    MOW_CHECK(!r.ok());
}

MOW_TEST(fnv1a64_known_vectors_and_stream_equivalence) {
    Fnv1a64 empty;
    MOW_CHECK(empty.digest() == 0xcbf29ce484222325ull);
    Fnv1a64 a;
    a.bytes(bytes_of("a"));
    MOW_CHECK(a.digest() == 0xaf63dc4c8601ec8cull);
    Fnv1a64 foobar;
    foobar.bytes(bytes_of("foobar"));
    MOW_CHECK(foobar.digest() == 0x85944171f73967e8ull);
    // Hashing fields directly equals hashing the bytes a ByteWriter produces for them.
    ByteWriter w;
    w.u32(7);
    w.i64(-9);
    w.boolean(true);
    Fnv1a64 via_bytes;
    via_bytes.bytes(w.data());
    Fnv1a64 direct;
    direct.u32(7);
    direct.i64(-9);
    direct.boolean(true);
    MOW_CHECK(via_bytes.digest() == direct.digest());
}

// Fnv1a64::bytes skips runs of zeros and ByteWriter writes whole values at once; both must give
// exactly what one byte at a time gives, at every length, alignment and share of zeros.
MOW_TEST(fnv1a64_bytes_equals_one_byte_at_a_time) {
    Pcg32 random(1, 1);
    std::vector<std::uint8_t> data(4096);
    for (const std::uint32_t one_nonzero_in : {1u, 2u, 16u, 1000u}) {
        for (std::uint8_t& b : data) b = random.next() % one_nonzero_in == 0 ? static_cast<std::uint8_t>(random.next()) : 0;
        for (const std::size_t from : {0u, 1u, 3u, 7u}) {
            for (const std::size_t length : {0u, 1u, 7u, 8u, 9u, 15u, 16u, 17u, 63u, 4000u}) {
                const std::span<const std::uint8_t> part(data.data() + from, length);
                Fnv1a64 whole;
                whole.bytes(part);
                Fnv1a64 single;
                for (const std::uint8_t b : part) single.u8(b);
                MOW_CHECK(whole.digest() == single.digest());
            }
        }
    }
}

MOW_TEST(byte_writer_writes_little_endian_and_reuses_its_buffer) {
    ByteWriter w;
    w.u64(0x0807060504030201ull);
    w.clear();
    w.u16(0x0201);
    w.u32(0x06050403);
    const std::array<std::int64_t, 2> values{-2, 0x0102};
    w.i64_each(values, [](std::int64_t v) { return v; });
    const std::vector<std::uint8_t> expected{1,    2,    3,    4,    5,    6,    0xFE, 0xFF, 0xFF, 0xFF, 0xFF,
                                             0xFF, 0xFF, 0xFF, 0x02, 0x01, 0,    0,    0,    0,    0,    0};
    MOW_CHECK(w.data() == expected);
}

MOW_TEST(sha256_known_vectors) {
    MOW_CHECK(hex(sha256({})) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    MOW_CHECK(hex(sha256(bytes_of("abc"))) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    MOW_CHECK(hex(sha256(bytes_of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"))) ==
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    // 55, 56 and 64 byte messages straddle the padding boundary.
    for (const std::size_t n : {55u, 56u, 63u, 64u, 65u, 119u, 120u, 128u}) {
        const std::vector<std::uint8_t> data(n, 'x');
        MOW_CHECK(sha256(data) == sha256(data));
        std::vector<std::uint8_t> other = data;
        other[n / 2] = 'y';
        MOW_CHECK(!(sha256(data) == sha256(other)));
    }
}
