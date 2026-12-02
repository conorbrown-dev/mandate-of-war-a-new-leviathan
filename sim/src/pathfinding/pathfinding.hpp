#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <utility>
#include <vector>

#include "mow/sim/fixed.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

using Fixed = mow::sim::Fixed;

// A place on the ground, in metres.
using GridPoint = std::pair<Fixed, Fixed>;
// A move of one cell: x and y are each -1, 0 or 1, and both are 0 for "nowhere".
using GridStep = std::pair<int, int>;

// The walkable grid, its traversal costs, A* paths, flow fields and line of sight.
//
// The grid and all the arithmetic are in Fixed or whole numbers: path costs add up exactly (so
// equal routes are equal on every machine, and ties go to the lower cell), cells are found by exact
// floor division, and line of sight compares crossing points as exact fractions. A caller whose
// position is finer than Fixed rounds it down, so that a point is never moved across a cell edge.
class Pathfinding {
public:
    // Every field that can change what happens next, in a fixed order, for the
    // full-state hash and save files. See src/simulation/manager_state.cpp.
    void write(mow::sim::ByteWriter& out) const;
    // The mirror of write(): replaces this state from bytes. False (state unspecified, the
    // caller discards it) when the buffer is short or names something that cannot exist.
    bool read(mow::sim::ByteReader& in);

    static constexpr std::size_t MAX_CACHED_FLOW_FIELDS = 128;

    Pathfinding(
        int grid_width,
        int grid_height,
        Fixed cell_size = Fixed::one(),
        Fixed origin_x = Fixed::zero(),
        Fixed origin_y = Fixed::zero()
    );
    // The grid over a theatre of this size, centred on the origin: 320 cells along the longer side,
    // none finer than a metre, and as many as it takes to cover each side. The counts are
    // ceil(side / cell) worked out from the exact cell (longer side / 320), not from the rounded
    // one, so the longer side never gains a cell. Both sides are more than zero.
    static Pathfinding over_theater(Fixed width, Fixed height);

    std::vector<GridPoint> find_path(Fixed sx, Fixed sy, Fixed dx, Fixed dy) const;
    // One step per cell, in row order: the way to the destination from there.
    std::vector<GridStep> generate_flow_field(Fixed dx, Fixed dy) const;
    bool prewarm_flow_field(Fixed dx, Fixed dy) const;
    GridStep flow_direction(Fixed x, Fixed y, Fixed dx, Fixed dy) const;
    bool has_line_of_sight(Fixed sx, Fixed sy, Fixed dx, Fixed dy) const;

    void set_cell(int x, int y, bool walkable);
    // Kept between a quarter and four; a cost of zero or less changes nothing.
    void set_traversal_cost(int x, int y, Fixed cost);
    // The least and the most a cell may cost to cross. The setter holds a cost to these, and a saved
    // grid with any other is refused.
    static Fixed least_traversal_cost() { return Fixed::from_ratio(1, 4); }
    static Fixed most_traversal_cost() { return Fixed::from_int(4); }
    void clear_traversal_costs();
    Fixed traversal_cost(int x, int y) const;
    Fixed movement_speed_multiplier(Fixed world_x, Fixed world_y) const;
    // Closes the cells within `radius` (rounded up to whole cells) of the cell the point is in.
    void block_world_area(Fixed world_x, Fixed world_y, Fixed radius);
    // Closes the cells a rectangle covers, and half a cell beyond it.
    void block_world_rectangle(Fixed world_x, Fixed world_y, Fixed half_width, Fixed half_height);
    // Closes exactly the cells a rectangle overlaps: a cell its edge only touches stays open.
    void block_world_footprint(Fixed world_x, Fixed world_y, Fixed half_width, Fixed half_height);
    bool is_walkable(int x, int y) const;
    void clear_blocks();
    void clear_cache();
    std::size_t cached_flow_field_count() const { return flow_field_cache_.size(); }
    std::size_t cached_flow_field_bytes() const;
    std::size_t flow_field_generation_count() const { return flow_field_generation_count_; }
    void reset_flow_field_generation_count() const { flow_field_generation_count_ = 0; }

    // How wide a cell is.
    Fixed cell_extent() const { return cell_size_; }
    // The cell a position is in, or INT_MIN when it is absurdly far away.
    int to_grid_x(Fixed x) const { return cell_of(x, origin_x_); }
    int to_grid_y(Fixed y) const { return cell_of(y, origin_y_); }
    // The grid's west and north edges.
    Fixed west_edge() const { return origin_x_; }
    Fixed north_edge() const { return origin_y_; }
    // The centres of the first and last cells each way.
    Fixed west_centre() const { return cell_centre(0, origin_x_); }
    Fixed east_centre() const { return cell_centre(grid_width_ - 1, origin_x_); }
    Fixed north_centre() const { return cell_centre(0, origin_y_); }
    Fixed south_centre() const { return cell_centre(grid_height_ - 1, origin_y_); }
    // The centre of a column or row of cells.
    Fixed to_world_x(int x) const { return cell_centre(x, origin_x_); }
    Fixed to_world_y(int y) const { return cell_centre(y, origin_y_); }
    int index(int x, int y) const;

private:
    int grid_width_;
    int grid_height_;
    Fixed cell_size_;
    Fixed origin_x_;
    Fixed origin_y_;
    std::vector<bool> walkable_;
    std::vector<Fixed> traversal_costs_;

    // The cell a world position is in, or INT_MIN when it is absurdly far away.
    int cell_of(Fixed value, Fixed origin) const;
    Fixed cost_at(int x, int y) const;
    Fixed cell_centre(int cell, Fixed origin) const;
    static Fixed heuristic(int x, int y, int dx, int dy);

    struct GridPos {
        int x, y;
        bool operator==(const GridPos& other) const { return x == other.x && y == other.y; }
        bool operator<(const GridPos& other) const { return y != other.y ? y < other.y : x < other.x; }
    };

    struct CachedDirection {
        std::int8_t x;
        std::int8_t y;
    };
    using CachedFlowField = std::vector<CachedDirection>;

    const CachedFlowField* ensure_flow_field(int destination_x, int destination_y) const;

    mutable std::map<GridPos, CachedFlowField> flow_field_cache_;
    mutable std::deque<GridPos> flow_field_cache_order_;
    mutable std::size_t flow_field_generation_count_{0};
};

} // namespace rts
