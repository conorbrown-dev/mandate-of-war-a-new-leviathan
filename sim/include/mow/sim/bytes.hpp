#pragma once
// Byte-exact serialization: fixed-width integers, little-endian, field by field.
// Never serialize or hash a struct's raw bytes (padding is indeterminate).
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace mow::sim {

class ByteWriter {
public:
    void u8(std::uint8_t v) { bytes_.push_back(v); }
    void u16(std::uint16_t v) { put(v, 2); }
    void u32(std::uint32_t v) { put(v, 4); }
    void u64(std::uint64_t v) { put(v, 8); }
    void i32(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
    void i64(std::int64_t v) { u64(static_cast<std::uint64_t>(v)); }
    void boolean(bool v) { u8(v ? 1 : 0); }
    void bytes(std::span<const std::uint8_t> data) { bytes_.insert(bytes_.end(), data.begin(), data.end()); }
    // The same bytes as one i64() for each element's raw value, written in one go (large grids).
    template<typename Range, typename Raw>
    void i64_each(const Range& range, Raw raw) {
        std::size_t at = bytes_.size();
        bytes_.resize(at + std::size(range) * 8);
        for (const auto& element : range) {
            store(bytes_.data() + at, static_cast<std::uint64_t>(static_cast<std::int64_t>(raw(element))), 8);
            at += 8;
        }
    }
    // Empties the writer and keeps its memory, for a buffer that is filled again and again.
    void clear() noexcept { bytes_.clear(); }
    const std::vector<std::uint8_t>& data() const noexcept { return bytes_; }
    std::size_t size() const noexcept { return bytes_.size(); }

private:
    static void store(std::uint8_t* to, std::uint64_t v, std::size_t count) noexcept {
        if constexpr (std::endian::native == std::endian::little) {
            std::memcpy(to, &v, count);
        } else {
            for (std::size_t i = 0; i < count; ++i) to[i] = static_cast<std::uint8_t>((v >> (8 * i)) & 0xFFu);
        }
    }
    void put(std::uint64_t v, std::size_t count) {
        const std::size_t at = bytes_.size();
        bytes_.resize(at + count);
        store(bytes_.data() + at, v, count);
    }
    std::vector<std::uint8_t> bytes_;
};

// Reads never go out of range: a short buffer sets the failure flag and yields zero.
class ByteReader {
public:
    explicit ByteReader(std::span<const std::uint8_t> data) noexcept : data_(data) {}
    std::uint8_t u8() { return static_cast<std::uint8_t>(get(1)); }
    std::uint16_t u16() { return static_cast<std::uint16_t>(get(2)); }
    std::uint32_t u32() { return static_cast<std::uint32_t>(get(4)); }
    std::uint64_t u64() { return get(8); }
    std::int32_t i32() { return static_cast<std::int32_t>(u32()); }
    std::int64_t i64() { return static_cast<std::int64_t>(u64()); }
    bool boolean() { return u8() != 0; }
    bool ok() const noexcept { return ok_; }
    std::size_t remaining() const noexcept { return data_.size() - pos_; }

private:
    std::uint64_t get(int count) {
        if (!ok_ || remaining() < static_cast<std::size_t>(count)) {
            ok_ = false;
            return 0;
        }
        std::uint64_t v = 0;
        for (int i = 0; i < count; ++i) v |= static_cast<std::uint64_t>(data_[pos_ + static_cast<std::size_t>(i)]) << (8 * i);
        pos_ += static_cast<std::size_t>(count);
        return v;
    }
    std::span<const std::uint8_t> data_;
    std::size_t pos_ = 0;
    bool ok_ = true;
};

}  // namespace mow::sim
