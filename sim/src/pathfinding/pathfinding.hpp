#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <utility>
#include <vector>

#include "simulation/coord.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

// The walkable grid, its traversal costs, A* paths, flow fields and line of sight.
//
// Since S16 the grid and all the arithmetic are in Fixed or whole numbers: path costs add up
// exactly (so equal routes are equal on every machine, and ties go to the lower cell), cells are
// found by exact floor division, and line of sight compares crossing points as exact fractions.
// Callers speak Coord at the edge.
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
        Coord cell_size = 1,
        Coord origin_x = 0,
        Coord origin_y = 0
    );

    std::vector<std::pair<Coord, Coord>> find_path(Coord sx, Coord sy, Coord dx, Coord dy) const;
    std::vector<std::pair<Coord, Coord>> generate_flow_field(Coord dx, Coord dy) const;
    bool prewarm_flow_field(Coord dx, Coord dy) const;
    std::pair<Coord, Coord> flow_direction(Coord x, Coord y, Coord dx, Coord dy) const;
    bool has_line_of_sight(Coord sx, Coord sy, Coord dx, Coord dy) const;

    void set_cell(int x, int y, bool walkable);
    void set_traversal_cost(int x, int y, Coord cost);
    void clear_traversal_costs();
    Coord traversal_cost(int x, int y) const;
    Coord movement_speed_multiplier(Coord world_x, Coord world_y) const;
    void block_world_area(Coord world_x, Coord world_y, Coord radius);
    void block_world_rectangle(Coord world_x, Coord world_y, Coord half_width, Coord half_height);
    bool is_walkable(int x, int y) const;
    void clear_blocks();
    void clear_cache();
    std::size_t cached_flow_field_count() const { return flow_field_cache_.size(); }
    std::size_t cached_flow_field_bytes() const;
    std::size_t flow_field_generation_count() const { return flow_field_generation_count_; }
    void reset_flow_field_generation_count() const { flow_field_generation_count_ = 0; }

    Coord cell_size() const { return to_coord(cell_size_); }
    int to_grid_x(Coord x) const;
    int to_grid_y(Coord y) const;
    // The same for callers already in Fixed.
    Fixed cell_extent() const { return cell_size_; }
    int to_grid_x(Fixed x) const { return cell_of(x, origin_x_); }
    int to_grid_y(Fixed y) const { return cell_of(y, origin_y_); }
    // The centres of the first and last cells each way.
    Fixed west_centre() const { return cell_centre(0, origin_x_); }
    Fixed east_centre() const { return cell_centre(grid_width_ - 1, origin_x_); }
    Fixed north_centre() const { return cell_centre(0, origin_y_); }
    Fixed south_centre() const { return cell_centre(grid_height_ - 1, origin_y_); }
    void block_world_rectangle(Fixed world_x, Fixed world_y, Fixed half_width, Fixed half_height);
    Coord to_world_x(int x) const;
    Coord to_world_y(int y) const;
    Coord min_world_x_center() const { return to_world_x(0); }
    Coord max_world_x_center() const { return to_world_x(grid_width_ - 1); }
    Coord min_world_y_center() const { return to_world_y(0); }
    Coord max_world_y_center() const { return to_world_y(grid_height_ - 1); }
    int index(int x, int y) const;

private:
    int grid_width_;
    int grid_height_;
    Fixed cell_size_;
    Fixed origin_x_;
    Fixed origin_y_;
    std::vector<bool> walkable_;
    std::vector<Fixed> traversal_costs_;

    // The cell a world position is in, or INT_MIN when it is not a number or absurdly far away.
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
