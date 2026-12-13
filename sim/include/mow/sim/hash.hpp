#pragma once
// State hashing. FNV-1a 64 over a canonical byte stream (the same bytes
// ByteWriter produces), plus SHA-256 for content and golden files.
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace mow::sim {

class Fnv1a64 {
public:
    void u8(std::uint8_t v) noexcept {
        hash_ ^= v;
        hash_ *= kPrime;
    }
    void u16(std::uint16_t v) noexcept { feed(v, 2); }
    void u32(std::uint32_t v) noexcept { feed(v, 4); }
    void u64(std::uint64_t v) noexcept { feed(v, 8); }
    void i32(std::int32_t v) noexcept { u32(static_cast<std::uint32_t>(v)); }
    void i64(std::int64_t v) noexcept { u64(static_cast<std::uint64_t>(v)); }
    void boolean(bool v) noexcept { u8(v ? 1 : 0); }
    // The same value as u8() for each byte. A zero byte only multiplies by the prime, so a run of
    // them is one multiplication by a power of it; a match's state is mostly zero bytes.
    void bytes(std::span<const std::uint8_t> data) noexcept {
        std::size_t i = 0;
        if constexpr (std::endian::native == std::endian::little) {
            std::uint64_t hash = hash_;
            for (; data.size() - i >= 8; i += 8) {
                std::uint64_t word = 0;
                std::memcpy(&word, data.data() + i, 8);
                unsigned left = 8;
                for (; word != 0; word >>= 8, --left) {
                    hash ^= word & 0xFFu;
                    hash *= kPrime;
                }
                hash *= kPrimePowers[left];
            }
            hash_ = hash;
        }
        for (; i < data.size(); ++i) u8(data[i]);
    }
    std::uint64_t digest() const noexcept { return hash_; }

private:
    static constexpr std::uint64_t kPrime = 1099511628211ULL;
    // kPrime to the power 0 to 8, modulo 2^64.
    static constexpr std::array<std::uint64_t, 9> kPrimePowers = [] {
        std::array<std::uint64_t, 9> powers{};
        std::uint64_t value = 1;
        for (std::uint64_t& power : powers) {
            power = value;
            value *= kPrime;
        }
        return powers;
    }();
    void feed(std::uint64_t v, int count) noexcept {
        for (int i = 0; i < count; ++i) u8(static_cast<std::uint8_t>((v >> (8 * i)) & 0xFFu));
    }
    std::uint64_t hash_ = 14695981039346656037ULL;
};

using Sha256Digest = std::array<std::uint8_t, 32>;
Sha256Digest sha256(std::span<const std::uint8_t> data) noexcept;

}  // namespace mow::sim
