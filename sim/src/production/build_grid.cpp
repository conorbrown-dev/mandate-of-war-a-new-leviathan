#include "production/build_grid.hpp"

#include "data/balance_rules.hpp"
#include "simulation/structure_sites.hpp"

namespace rts::construction {

namespace {
std::int64_t floor_div(std::int64_t a, std::int64_t b) {
    const std::int64_t q = a / b;
    return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
}
std::int64_t ceil_div(std::int64_t a, std::int64_t b) { return -floor_div(-a, b); }
// The middle of two positions, rounded down to a raw unit.
Fixed middle(Fixed a, Fixed b) { return Fixed::from_raw(floor_div(a.raw() + b.raw(), 2)); }

struct Axis {
    std::int64_t first;
    Fixed centre, half;
};
// One axis of a footprint of `cells` cells snapped from `value`.
template <class Line, class Cell>
Axis snap_axis(const BuildGrid& grid, Fixed edge, Fixed value, int cells, Line line, Cell cell) {
    std::int64_t first;
    if (cells % 2 == 1) {
        first = cell(value) - (cells - 1) / 2;
    } else {
        // The nearest grid line, a half rounded up: floor((2 * offset * n + nav) / (2 * nav)).
        const std::int64_t nav = grid.nav_cell.raw();
        const std::int64_t nearest = floor_div(2 * (value - edge).raw() * grid.per_nav_cell + nav, 2 * nav);
        first = nearest - cells / 2;
    }
    const Fixed low = line(first), high = line(first + cells);
    return {first, middle(low, high), Fixed::from_raw(floor_div((high - low).raw(), 2))};
}
}  // namespace

Fixed BuildGrid::line_x(std::int64_t k) const { return west + Fixed::from_raw(floor_div(k * nav_cell.raw(), per_nav_cell)); }
Fixed BuildGrid::line_y(std::int64_t k) const { return north + Fixed::from_raw(floor_div(k * nav_cell.raw(), per_nav_cell)); }
std::int64_t BuildGrid::cell_x(Fixed x) const { return floor_div((x - west).raw() * per_nav_cell, nav_cell.raw()); }
std::int64_t BuildGrid::cell_y(Fixed y) const { return floor_div((y - north).raw() * per_nav_cell, nav_cell.raw()); }
Fixed BuildGrid::cell() const { return Fixed::from_raw(floor_div(nav_cell.raw(), per_nav_cell)); }

BuildGrid build_grid(const Pathfinding& ground) {
    BuildGrid grid;
    grid.west = ground.west_edge();
    grid.north = ground.north_edge();
    grid.nav_cell = ground.cell_extent();
    grid.per_nav_cell = balance_rules().structures.build_cells_per_nav_cell;
    return grid;
}

int footprint_cells(const BuildGrid& grid, Fixed metres) {
    if (metres <= Fixed::zero()) return 0;
    return static_cast<int>(ceil_div(metres.raw() * grid.per_nav_cell, grid.nav_cell.raw()));
}

GridFootprint structure_at_cells(const BuildGrid& grid, uint8_t structure_type, std::int64_t first_x, std::int64_t first_y) {
    GridFootprint footprint;
    const StructureSiteRules rules = structure_site_rules(structure_type);
    footprint.cells_x = footprint_cells(grid, rules.footprint_x);
    footprint.cells_y = footprint_cells(grid, rules.footprint_y);
    if (footprint.cells_x == 0 || footprint.cells_y == 0) return GridFootprint{};
    footprint.first_x = first_x;
    footprint.first_y = first_y;
    const Fixed west = grid.line_x(first_x), east = grid.line_x(first_x + footprint.cells_x);
    const Fixed north = grid.line_y(first_y), south = grid.line_y(first_y + footprint.cells_y);
    footprint.x = middle(west, east);
    footprint.y = middle(north, south);
    footprint.half_x = Fixed::from_raw(floor_div((east - west).raw(), 2));
    footprint.half_y = Fixed::from_raw(floor_div((south - north).raw(), 2));
    return footprint;
}

GridFootprint snap_structure(const BuildGrid& grid, uint8_t structure_type, Fixed x, Fixed y) {
    const StructureSiteRules rules = structure_site_rules(structure_type);
    const int cells_x = footprint_cells(grid, rules.footprint_x);
    const int cells_y = footprint_cells(grid, rules.footprint_y);
    if (cells_x == 0 || cells_y == 0) {
        GridFootprint none;
        none.x = x;
        none.y = y;
        return none;
    }
    const Axis ax = snap_axis(grid, grid.west, x, cells_x, [&](std::int64_t k) { return grid.line_x(k); },
                              [&](Fixed v) { return grid.cell_x(v); });
    const Axis ay = snap_axis(grid, grid.north, y, cells_y, [&](std::int64_t k) { return grid.line_y(k); },
                              [&](Fixed v) { return grid.cell_y(v); });
    return structure_at_cells(grid, structure_type, ax.first, ay.first);
}

bool on_build_grid(const BuildGrid& grid, uint8_t structure_type, Fixed x, Fixed y) {
    const GridFootprint snapped = snap_structure(grid, structure_type, x, y);
    return snapped.cells_x > 0 && snapped.x == x && snapped.y == y;
}

GridFootprint command_post_cells(const BuildGrid& grid, Fixed x, Fixed y) {
    const Fixed two = Fixed::from_int(2);
    const Fixed half_x = balance_rules().structures.observers.command_post_footprint_x / two;
    const Fixed half_y = balance_rules().structures.observers.command_post_footprint_y / two;
    GridFootprint footprint;
    footprint.first_x = grid.cell_x(x - half_x);
    footprint.first_y = grid.cell_y(y - half_y);
    // The last cell touched: the east and south edges belong to the cell they end, not the next.
    const std::int64_t last_x = grid.cell_x(x + half_x - Fixed::from_raw(1));
    const std::int64_t last_y = grid.cell_y(y + half_y - Fixed::from_raw(1));
    footprint.cells_x = static_cast<int>(last_x - footprint.first_x + 1);
    footprint.cells_y = static_cast<int>(last_y - footprint.first_y + 1);
    const Fixed west = grid.line_x(footprint.first_x), east = grid.line_x(last_x + 1);
    const Fixed north = grid.line_y(footprint.first_y), south = grid.line_y(last_y + 1);
    footprint.x = middle(west, east);
    footprint.y = middle(north, south);
    footprint.half_x = Fixed::from_raw(floor_div((east - west).raw(), 2));
    footprint.half_y = Fixed::from_raw(floor_div((south - north).raw(), 2));
    return footprint;
}

}  // namespace rts::construction
