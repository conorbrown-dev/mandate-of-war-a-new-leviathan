#pragma once
#include <cstdint>
#include <vector>
#include <string>

#include "mow/sim/fixed.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

using Fixed = mow::sim::Fixed;

// The ground's heights on a 320 square grid, loaded from a heightfield file
// (simulation/heightfield_text.hpp).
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
    void load_from_file(const std::string& path, Fixed height_scale = Fixed::one());
    // Both more than zero, or nothing changes.
    void set_world_bounds(Fixed width, Fixed height);
    // Ground height in metres at a world position; 0 outside the world or with no terrain loaded.
    Fixed height_at(Fixed x, Fixed y) const;
    // Sets every height point touching the rectangle to one level.
    bool flatten_rect(Fixed x, Fixed y, Fixed half_x, Fixed half_y, Fixed level);
    uint32_t revision() const { return revision_; }
    const std::vector<Fixed>& data() const { return heights_; }
private:
    std::vector<Fixed> heights_;
    Fixed world_width_ = Fixed::from_int(320);
    Fixed world_height_ = Fixed::from_int(320);
    uint32_t revision_ = 0;
};
}
