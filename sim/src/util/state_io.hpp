#pragma once

// Small helpers shared by the state serializers. Floats travel as their
// IEEE-754 bit pattern (the fixed-point stage replaces them with integers);
// every layout is field by field, little-endian, never raw struct bytes.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "mow/sim/amount.hpp"
#include "mow/sim/bytes.hpp"
#include "mow/sim/fixed.hpp"

namespace rts::state_io {

inline void put_f32(mow::sim::ByteWriter& out, float v) {
    std::uint32_t bits = 0;
    static_assert(sizeof(bits) == sizeof(v), "float is 32 bits");
    std::memcpy(&bits, &v, sizeof(bits));
    out.u32(bits);
}

inline float get_f32(mow::sim::ByteReader& in) {
    const std::uint32_t bits = in.u32();
    float v = 0.0f;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
}

inline void put_fixed(mow::sim::ByteWriter& out, mow::sim::Fixed v) { out.i64(v.raw()); }
inline mow::sim::Fixed get_fixed(mow::sim::ByteReader& in) { return mow::sim::Fixed::from_raw(in.i64()); }

// A number that may not be there: whether it is, then the number (zero when it is not).
inline void put_optional_fixed(mow::sim::ByteWriter& out, const std::optional<mow::sim::Fixed>& v) {
    out.boolean(v.has_value());
    put_fixed(out, v.value_or(mow::sim::Fixed()));
}
inline std::optional<mow::sim::Fixed> get_optional_fixed(mow::sim::ByteReader& in) {
    const bool there = in.boolean();
    const mow::sim::Fixed value = get_fixed(in);
    if (!there) return std::nullopt;
    return value;
}

inline void put_amount(mow::sim::ByteWriter& out, mow::sim::Amount v) { out.i64(v.raw()); }
inline mow::sim::Amount get_amount(mow::sim::ByteReader& in) { return mow::sim::Amount::from_raw(in.i64()); }

inline void put_f64(mow::sim::ByteWriter& out, double v) {
    std::uint64_t bits = 0;
    static_assert(sizeof(bits) == sizeof(v), "double is 64 bits");
    std::memcpy(&bits, &v, sizeof(bits));
    out.u64(bits);
}

inline double get_f64(mow::sim::ByteReader& in) {
    const std::uint64_t bits = in.u64();
    double v = 0.0;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
}

// A count read from a file may not claim more elements than bytes remain.
inline bool plausible(const mow::sim::ByteReader& in, std::uint64_t count, std::size_t min_bytes_each) {
    return in.ok() && count * min_bytes_each <= in.remaining();
}

inline void put_string(mow::sim::ByteWriter& out, const std::string& text) {
    out.u32(static_cast<std::uint32_t>(text.size()));
    for (const char c : text) out.u8(static_cast<std::uint8_t>(c));
}

inline bool get_string(mow::sim::ByteReader& in, std::string& text) {
    const std::uint32_t size = in.u32();
    if (!plausible(in, size, 1)) return false;
    text.clear();
    for (std::uint32_t i = 0; i < size; ++i) text.push_back(static_cast<char>(in.u8()));
    return in.ok();
}

inline void put_ids(mow::sim::ByteWriter& out, const std::vector<std::uint32_t>& ids) {
    out.u32(static_cast<std::uint32_t>(ids.size()));
    for (const std::uint32_t id : ids) out.u32(id);
}

inline bool get_ids(mow::sim::ByteReader& in, std::vector<std::uint32_t>& ids) {
    ids.clear();
    const std::uint32_t count = in.u32();
    if (!plausible(in, count, 4)) return false;
    for (std::uint32_t i = 0; i < count; ++i) ids.push_back(in.u32());
    return in.ok();
}

} // namespace rts::state_io
