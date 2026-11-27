#pragma once
#include <cstdint>
#include <vector>
#include <string>

#include "simulation/coord.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {
// A heightfield file is JSON: {"format":"heightfield","version":1,"width":W,
// "height":H,"heights":[...]}, in row order with heights in meters.
struct Heightfield {
    int width = 0;
    int height = 0;
    std::vector<Coord> heights;
};
Heightfield read_heightfield(const std::string& path);
void write_heightfield(const std::string& path, int width, int height, const std::vector<Coord>& heights);

class Terrain {
public:
    // Every field that can change what happens next, in a fixed order, for the
    // full-state hash and save files. See src/simulation/manager_state.cpp.
    void write(mow::sim::ByteWriter& out) const;
    // The mirror of write(): replaces this state from bytes. False (state unspecified, the
    // caller discards it) when the buffer is short or names something that cannot exist.
    bool read(mow::sim::ByteReader& in);

    static constexpr int GRID_SIZE = 320;
    // height_scale multiplies every sample, so a theater drawn at another size
    // keeps the slopes of the authored one.
    void load_from_file(const std::string& path, Coord height_scale = 1);
    void set_world_bounds(Coord width, Coord height);
    // Ground height in metres at a world position; 0 outside the world or with no terrain loaded.
    // Every height is held, and every step computed, in Fixed (S15); the Coord form converts at
    // the edge and the Fixed form is for callers that are already converted.
    Coord height_at(Coord x, Coord y) const { return to_coord(height_at(to_fixed(x), to_fixed(y))); }
    Fixed height_at(Fixed x, Fixed y) const;
    // Sets every height point touching the rectangle to one level.
    bool flatten_rect(Coord x, Coord y, Coord half_x, Coord half_y, Coord level);
    uint32_t revision() const { return revision_; }
    const std::vector<Fixed>& data() const { return heights_; }
private:
    std::vector<Fixed> heights_;
    Fixed world_width_ = Fixed::from_int(320);
    Fixed world_height_ = Fixed::from_int(320);
    uint32_t revision_ = 0;
};
}
