#pragma once
// State hashing. FNV-1a 64 over a canonical byte stream (the same bytes
// ByteWriter produces), plus SHA-256 for content and golden files.
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace mow::sim {

class Fnv1a64 {
public:
    void u8(std::uint8_t v) noexcept {
        hash_ ^= v;
        hash_ *= 1099511628211ULL;
    }
    void u16(std::uint16_t v) noexcept { feed(v, 2); }
    void u32(std::uint32_t v) noexcept { feed(v, 4); }
    void u64(std::uint64_t v) noexcept { feed(v, 8); }
    void i32(std::int32_t v) noexcept { u32(static_cast<std::uint32_t>(v)); }
    void i64(std::int64_t v) noexcept { u64(static_cast<std::uint64_t>(v)); }
    void boolean(bool v) noexcept { u8(v ? 1 : 0); }
    void bytes(std::span<const std::uint8_t> data) noexcept {
        for (const std::uint8_t b : data) u8(b);
    }
    std::uint64_t digest() const noexcept { return hash_; }

private:
    void feed(std::uint64_t v, int count) noexcept {
        for (int i = 0; i < count; ++i) u8(static_cast<std::uint8_t>((v >> (8 * i)) & 0xFFu));
    }
    std::uint64_t hash_ = 14695981039346656037ULL;
};

using Sha256Digest = std::array<std::uint8_t, 32>;
Sha256Digest sha256(std::span<const std::uint8_t> data) noexcept;

}  // namespace mow::sim
