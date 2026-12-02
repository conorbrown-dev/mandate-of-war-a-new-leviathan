#pragma once
// Production: the build grid structures stand on.
//
// A build cell is a ground navigation cell divided `build_cells_per_nav_cell` ways each side
// (balance.json, structures): 31.25 m on a 40 km theatre, a quarter metre on a small test theatre.
// The grid starts at the navigation grid's own west and north edges, and line k of it lies at
// edge + floor(k * nav cell / n) in raw fixed-point units, so every n-th line is exactly a
// navigation cell's edge and build cells nest inside navigation cells. All of it is integer arithmetic.
//
// A structure covers whole build cells: each side of its footprint is rounded up to whole cells.
// A side of an even number of cells is centred on a grid line, an odd number on a cell middle.

#include <cstdint>

#include "pathfinding/pathfinding.hpp"
#include "simulation/number_types.hpp"

namespace rts::construction {

struct BuildGrid {
    Fixed west, north;     // the navigation grid's own edges
    Fixed nav_cell;        // a navigation cell's side
    int per_nav_cell = 1;  // build cells across one navigation cell

    // The position of grid line k each way.
    Fixed line_x(std::int64_t k) const;
    Fixed line_y(std::int64_t k) const;
    // The build cell a position is in each way (floor, so negative positions go west and north).
    std::int64_t cell_x(Fixed x) const;
    std::int64_t cell_y(Fixed y) const;
    // A build cell's side, as near as the raw units give it (exact for 125 m and 1 m cells).
    Fixed cell() const;
};

// The grid over the ground navigation grid.
BuildGrid build_grid(const Pathfinding& ground);

// A footprint on the grid: how many cells each way, and where it stands.
struct GridFootprint {
    int cells_x = 0, cells_y = 0;
    std::int64_t first_x = 0, first_y = 0;   // the west and north cells it covers
    Fixed x, y;                              // its centre
    Fixed half_x, half_y;                    // half its side each way
};

// The whole cells a footprint of this many metres covers each way, rounded up; zero for none.
int footprint_cells(const BuildGrid& grid, Fixed metres);

// The footprint of a structure of this kind snapped to the grid from a point. The cell is chosen
// from the floor of the point, so one point always gives one site. A kind with no footprint gives
// cells_x == 0 and the point back unchanged.
GridFootprint snap_structure(const BuildGrid& grid, uint8_t structure_type, Fixed x, Fixed y);

// The footprint of a structure of this kind whose first cells are (first_x, first_y).
GridFootprint structure_at_cells(const BuildGrid& grid, uint8_t structure_type, std::int64_t first_x, std::int64_t first_y);

// Whether (x, y) is exactly where a structure of this kind snaps to from it.
bool on_build_grid(const BuildGrid& grid, uint8_t structure_type, Fixed x, Fixed y);

// The command post's ground on the grid: every build cell its footprint touches.
GridFootprint command_post_cells(const BuildGrid& grid, Fixed x, Fixed y);

}  // namespace rts::construction
