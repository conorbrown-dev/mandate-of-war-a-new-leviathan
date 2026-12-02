#pragma once
#include <cstdint>
#include <vector>
#include <string>

#include "mow/sim/fixed.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

using Fixed = mow::sim::Fixed;

// A heightfield as the content layer hands it over: width x height samples in row order, heights in
// metres. A source need not give the samples of a grid the terrain cannot take, which it refuses by
// its size.
struct HeightfieldDefinition {
    int width = 0;
    int height = 0;
    std::vector<Fixed> heights;
};

// The ground's heights on a 320 square grid.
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
    // keeps the slopes of the authored one. Throws std::runtime_error, naming `name`, for a scale
    // that is not above zero or a grid that is not GRID_SIZE square.
    void load(const HeightfieldDefinition& field, Fixed height_scale, const std::string& name);
    // The same for the heightfield the definition source calls `path`, which also throws for what
    // the source refuses (data/definition_source.hpp).
    void load_from_file(const std::string& path, Fixed height_scale = Fixed::one());
    // Both more than zero, or nothing changes.
    void set_world_bounds(Fixed width, Fixed height);
    // Ground height in metres at a world position; 0 outside the world or with no terrain loaded.
    Fixed height_at(Fixed x, Fixed y) const;
    // Sets every height point touching the rectangle to one level.
    bool flatten_rect(Fixed x, Fixed y, Fixed half_x, Fixed half_y, Fixed level);
    // The height points a rectangle touches, the ones flatten_rect would set: columns
    // first_x..last_x and rows first_y..last_y, both ends included.
    struct SampleSpan {
        int first_x = 0, last_x = -1, first_y = 0, last_y = -1;
        bool shares_with(const SampleSpan& other) const {
            return first_x <= other.last_x && other.first_x <= last_x && first_y <= other.last_y && other.first_y <= last_y;
        }
    };
    SampleSpan sample_span(Fixed x, Fixed y, Fixed half_x, Fixed half_y) const;
    uint32_t revision() const { return revision_; }
    // A new match counts its changes to the ground from nothing.
    void restart_revision() { revision_ = 0; }
    const std::vector<Fixed>& data() const { return heights_; }
private:
    std::vector<Fixed> heights_;
    Fixed world_width_ = Fixed::from_int(320);
    Fixed world_height_ = Fixed::from_int(320);
    uint32_t revision_ = 0;
};
}
