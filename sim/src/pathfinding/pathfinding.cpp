#include "pathfinding/pathfinding.hpp"

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <limits>
#include <queue>
#include <stdexcept>

#include "util/host_io.hpp"

namespace rts {

namespace {

std::size_t checked_grid_size(int width, int height, Fixed cell_size) {
    if (width <= 0 || height <= 0 || cell_size <= Fixed::zero()) {
        throw std::invalid_argument("Pathfinding grid dimensions and cell size must be more than zero");
    }

    const auto width_size = static_cast<std::size_t>(width);
    const auto height_size = static_cast<std::size_t>(height);
    if (width_size > static_cast<std::size_t>(std::numeric_limits<int>::max()) / height_size) {
        throw std::length_error("Pathfinding grid is too large for indexed storage");
    }
    return width_size * height_size;
}

// floor(a / b) for b > 0, exact in integers.
std::int64_t floor_div(std::int64_t a, std::int64_t b) {
    std::int64_t quotient = a / b;
    if ((a % b != 0) && (a < 0)) --quotient;
    return quotient;
}

constexpr int NEIGHBOR_X[] = {0, 0, -1, 1};
constexpr int NEIGHBOR_Y[] = {-1, 1, 0, 0};

// "How far along the ray" as an exact fraction: numerator / length, both whole numbers of raw
// units. Two of them are compared by cross-multiplying in 128 bits, so a ray that passes exactly
// through a corner is seen to, and one that misses it by a single unit is not.
struct Crossing {
    bool never = true;
    std::uint64_t numerator = 0;
    std::uint64_t length = 1;
};

// -1, 0 or 1 as a comes before, with, or after b.
int compare(const Crossing& a, const Crossing& b) {
    if (a.never || b.never) return a.never == b.never ? 0 : (a.never ? 1 : -1);
    const auto left = mow::sim::detail::mul_u64(a.numerator, b.length);
    const auto right = mow::sim::detail::mul_u64(b.numerator, a.length);
    if (left.hi != right.hi) return left.hi < right.hi ? -1 : 1;
    if (left.lo != right.lo) return left.lo < right.lo ? -1 : 1;
    return 0;
}

std::uint64_t magnitude(std::int64_t value) {
    return value < 0 ? static_cast<std::uint64_t>(-value) : static_cast<std::uint64_t>(value);
}

// A cell number as a place in the per-cell arrays. It is one index() gave for a cell on the grid,
// so it is never negative.
constexpr std::size_t at(int cell) { return static_cast<std::size_t>(cell); }

} // namespace

Pathfinding::Pathfinding(int grid_width, int grid_height, Fixed cell_size, Fixed origin_x, Fixed origin_y)
    : grid_width_(grid_width),
      grid_height_(grid_height),
      cell_size_(cell_size),
      origin_x_(origin_x),
      origin_y_(origin_y),
      walkable_(checked_grid_size(grid_width, grid_height, cell_size), true),
      traversal_costs_(walkable_.size(), Fixed::one()) {}

Pathfinding Pathfinding::over_theater(Fixed width, Fixed height) {
    // A 40 km theatre has 125 m cells rather than 40,000 x 40,000 cells of a metre.
    constexpr std::int64_t kResolution = 320;
    const Fixed extent = mow::sim::max(width, height);
    const bool coarse = extent > Fixed::from_int(kResolution);
    const Fixed cell = coarse ? extent / Fixed::from_int(kResolution) : Fixed::one();
    const auto cells = [extent, coarse](Fixed side) {
        if (!coarse) return static_cast<int>((side.raw() + Fixed::kOneRaw - 1) / Fixed::kOneRaw);
        // ceil(side * 320 / extent). Sides beyond any map give up low bits so that the product fits.
        std::int64_t part = side.raw(), whole = extent.raw();
        while (whole > std::numeric_limits<std::int64_t>::max() / (kResolution + 1)) {
            part >>= 1;
            whole >>= 1;
        }
        return static_cast<int>(std::max<std::int64_t>(1, (part * kResolution + whole - 1) / whole));
    };
    const Fixed two = Fixed::from_int(2);
    return Pathfinding(cells(width), cells(height), cell, -width / two, -height / two);
}

int Pathfinding::index(int x, int y) const {
    return y * grid_width_ + x;
}

int Pathfinding::cell_of(Fixed value, Fixed origin) const {
    const std::int64_t cell = floor_div((value - origin).raw(), cell_size_.raw());
    if (cell < std::numeric_limits<int>::min() || cell > std::numeric_limits<int>::max()) {
        return std::numeric_limits<int>::min();
    }
    return static_cast<int>(cell);
}

Fixed Pathfinding::cell_centre(int cell, Fixed origin) const {
    return origin + Fixed::from_int(cell) * cell_size_ + cell_size_ / Fixed::from_int(2);
}

void Pathfinding::set_cell(int x, int y, bool walkable) {
    if (x < 0 || x >= grid_width_ || y < 0 || y >= grid_height_) {
        return;
    }

    const int cell_index = index(x, y);
    if (walkable_[at(cell_index)] != walkable) {
        walkable_[at(cell_index)] = walkable;
        clear_cache();
    }
}

void Pathfinding::set_traversal_cost(int x, int y, Fixed cost) {
    if (x < 0 || x >= grid_width_ || y < 0 || y >= grid_height_ || cost <= Fixed::zero()) return;
    const Fixed bounded_cost = mow::sim::clamp(cost, least_traversal_cost(), most_traversal_cost());
    const int cell_index = index(x, y);
    if (traversal_costs_[at(cell_index)] != bounded_cost) {
        traversal_costs_[at(cell_index)] = bounded_cost;
        clear_cache();
    }
}

void Pathfinding::clear_traversal_costs() {
    std::fill(traversal_costs_.begin(), traversal_costs_.end(), Fixed::one());
    clear_cache();
}

Fixed Pathfinding::cost_at(int x, int y) const {
    if (x < 0 || x >= grid_width_ || y < 0 || y >= grid_height_) return Fixed::one();
    return traversal_costs_[at(index(x, y))];
}

Fixed Pathfinding::traversal_cost(int x, int y) const { return cost_at(x, y); }

Fixed Pathfinding::movement_speed_multiplier(Fixed world_x, Fixed world_y) const {
    const Fixed cost = cost_at(to_grid_x(world_x), to_grid_y(world_y));
    return mow::sim::clamp(Fixed::one() / cost, Fixed::from_ratio(1, 2), Fixed::from_ratio(7, 4));
}

void Pathfinding::block_world_area(Fixed world_x, Fixed world_y, Fixed radius) {
    if (radius < Fixed::zero()) return;
    const int center_x = to_grid_x(world_x);
    const int center_y = to_grid_y(world_y);
    // A point too far off to have a cell closes nothing.
    if (center_x == std::numeric_limits<int>::min() || center_y == std::numeric_limits<int>::min()) return;
    // ceil(radius / cell), in whole raw units. (Divided first, so the longest radius cannot overflow.)
    const std::int64_t reach = radius.raw();
    const int cell_radius = static_cast<int>(std::clamp<std::int64_t>(
        reach / cell_size_.raw() + (reach % cell_size_.raw() != 0 ? 1 : 0), 0, grid_width_ + grid_height_));
    // A cell is blocked when its distance in cells is at most cell_radius + 0.01. In whole numbers:
    // 10000 * (dx*dx + dy*dy) <= (100 * cell_radius + 1) squared.
    const std::int64_t limit = (std::int64_t{100} * cell_radius + 1) * (std::int64_t{100} * cell_radius + 1);
    for (int y = center_y - cell_radius; y <= center_y + cell_radius; ++y) {
        for (int x = center_x - cell_radius; x <= center_x + cell_radius; ++x) {
            if (x < 0 || x >= grid_width_ || y < 0 || y >= grid_height_) continue;
            const std::int64_t dx = x - center_x, dy = y - center_y;
            if (10000 * (dx * dx + dy * dy) <= limit) set_cell(x, y, false);
        }
    }
}

void Pathfinding::block_world_rectangle(Fixed x, Fixed y, Fixed half_width, Fixed half_height) {
    if (half_width < Fixed::zero() || half_height < Fixed::zero()) return;
    const Fixed half_cell = cell_size_ / Fixed::from_int(2);
    const Fixed reach_x = half_width + half_cell, reach_y = half_height + half_cell;
    // Clamped to the grid first, so a rectangle far outside costs nothing.
    const int min_x = std::max(cell_of(x - reach_x, origin_x_), 0);
    const int max_x = std::min(cell_of(x + reach_x, origin_x_), grid_width_ - 1);
    const int min_y = std::max(cell_of(y - reach_y, origin_y_), 0);
    const int max_y = std::min(cell_of(y + reach_y, origin_y_), grid_height_ - 1);
    for (int row = min_y; row <= max_y; ++row) {
        for (int column = min_x; column <= max_x; ++column) {
            set_cell(column, row, false);
        }
    }
}

void Pathfinding::block_world_footprint(Fixed x, Fixed y, Fixed half_width, Fixed half_height) {
    if (half_width <= Fixed::zero() || half_height <= Fixed::zero()) return;
    // The last cell is the one holding a point a raw unit short of the far edge.
    const Fixed short_of = Fixed::from_raw(1);
    const int min_x = std::max(cell_of(x - half_width, origin_x_), 0);
    const int max_x = std::min(cell_of(x + half_width - short_of, origin_x_), grid_width_ - 1);
    const int min_y = std::max(cell_of(y - half_height, origin_y_), 0);
    const int max_y = std::min(cell_of(y + half_height - short_of, origin_y_), grid_height_ - 1);
    for (int row = min_y; row <= max_y; ++row) {
        for (int column = min_x; column <= max_x; ++column) {
            set_cell(column, row, false);
        }
    }
}

bool Pathfinding::is_walkable(int x, int y) const {
    if (x < 0 || x >= grid_width_ || y < 0 || y >= grid_height_) {
        return false;
    }
    return walkable_[at(index(x, y))];
}

void Pathfinding::clear_blocks() {
    std::fill(walkable_.begin(), walkable_.end(), true);
    clear_cache();
}

Fixed Pathfinding::heuristic(int x, int y, int dx, int dy) {
    // Traversal costs may be lower than one on completed roads. Scale the
    // Manhattan lower bound by the cheapest possible cell so A* remains
    // admissible when road routes are cheaper than direct off-road travel.
    return Fixed::from_ratio(std::abs(x - dx) + std::abs(y - dy), 4);
}

std::vector<GridPoint> Pathfinding::find_path(Fixed sx, Fixed sy, Fixed dx, Fixed dy) const {
    const int sx_grid = to_grid_x(sx);
    const int sy_grid = to_grid_y(sy);
    const int dx_grid = to_grid_x(dx);
    const int dy_grid = to_grid_y(dy);

    if (!is_walkable(sx_grid, sy_grid) || !is_walkable(dx_grid, dy_grid)) {
        return {};
    }

    if (sx_grid == dx_grid && sy_grid == dy_grid) {
        return {{to_world_x(dx_grid), to_world_y(dy_grid)}};
    }

    struct OpenNode {
        int cell;
        Fixed g_score;
        Fixed f_score;
    };
    // A strict total order (score, then distance, then cell), so every machine pops the same node.
    struct LowerScoreFirst {
        bool operator()(const OpenNode& lhs, const OpenNode& rhs) const {
            if (lhs.f_score != rhs.f_score) {
                return lhs.f_score > rhs.f_score;
            }
            if (lhs.g_score != rhs.g_score) {
                return lhs.g_score > rhs.g_score;
            }
            return lhs.cell > rhs.cell;
        }
    };

    const int cell_count = grid_width_ * grid_height_;
    const int start_cell = index(sx_grid, sy_grid);
    const int destination_cell = index(dx_grid, dy_grid);
    const Fixed unreached = Fixed::max();
    std::vector<Fixed> g_scores(static_cast<std::size_t>(cell_count), unreached);
    std::vector<int> came_from(static_cast<std::size_t>(cell_count), -1);
    std::vector<bool> closed(static_cast<std::size_t>(cell_count), false);
    std::priority_queue<OpenNode, std::vector<OpenNode>, LowerScoreFirst> open_set;

    g_scores[at(start_cell)] = Fixed::zero();
    open_set.push({start_cell, Fixed::zero(), heuristic(sx_grid, sy_grid, dx_grid, dy_grid)});

    while (!open_set.empty()) {
        const OpenNode current = open_set.top();
        open_set.pop();

        if (closed[at(current.cell)] || current.g_score != g_scores[at(current.cell)]) {
            continue;
        }

        if (current.cell == destination_cell) {
            std::vector<GridPoint> path;
            for (int cell = destination_cell; cell != -1; cell = came_from[at(cell)]) {
                path.push_back({to_world_x(cell % grid_width_), to_world_y(cell / grid_width_)});
            }
            std::reverse(path.begin(), path.end());
            return path;
        }

        closed[at(current.cell)] = true;
        const int current_x = current.cell % grid_width_;
        const int current_y = current.cell / grid_width_;
        for (int direction = 0; direction < 4; ++direction) {
            const int neighbor_x = current_x + NEIGHBOR_X[direction];
            const int neighbor_y = current_y + NEIGHBOR_Y[direction];
            if (!is_walkable(neighbor_x, neighbor_y)) {
                continue;
            }

            const int neighbor_cell = index(neighbor_x, neighbor_y);
            if (closed[at(neighbor_cell)]) {
                continue;
            }

            const Fixed tentative_g = current.g_score + cost_at(neighbor_x, neighbor_y);
            if (tentative_g < g_scores[at(neighbor_cell)]) {
                g_scores[at(neighbor_cell)] = tentative_g;
                came_from[at(neighbor_cell)] = current.cell;
                open_set.push({
                    neighbor_cell,
                    tentative_g,
                    tentative_g + heuristic(neighbor_x, neighbor_y, dx_grid, dy_grid)
                });
            }
        }
    }

    return {};
}

std::vector<GridStep> Pathfinding::generate_flow_field(Fixed dx, Fixed dy) const {
    const int dx_grid = to_grid_x(dx);
    const int dy_grid = to_grid_y(dy);
    const CachedFlowField* cached = ensure_flow_field(dx_grid, dy_grid);
    std::vector<GridStep> flow_field(static_cast<std::size_t>(grid_width_ * grid_height_), GridStep{0, 0});
    if (!cached) {
        return flow_field;
    }

    for (std::size_t cell = 0; cell < cached->size(); ++cell) {
        flow_field[cell] = {(*cached)[cell].x, (*cached)[cell].y};
    }
    return flow_field;
}

bool Pathfinding::prewarm_flow_field(Fixed dx, Fixed dy) const {
    return ensure_flow_field(to_grid_x(dx), to_grid_y(dy)) != nullptr;
}

const Pathfinding::CachedFlowField* Pathfinding::ensure_flow_field(int dx_grid, int dy_grid) const {
    const GridPos destination{dx_grid, dy_grid};
    auto existing = flow_field_cache_.find(destination);
    if (existing != flow_field_cache_.end()) {
        return &existing->second;
    }
    if (!is_walkable(dx_grid, dy_grid)) {
        return nullptr;
    }

    ++flow_field_generation_count_;

    CachedFlowField flow_field(
        static_cast<std::size_t>(grid_width_ * grid_height_),
        CachedDirection{0, 0}
    );
    const Fixed unreached = Fixed::max();
    std::vector<int> came_from(static_cast<std::size_t>(grid_width_ * grid_height_), -1);
    std::vector<Fixed> distance(static_cast<std::size_t>(grid_width_ * grid_height_), unreached);
    // (distance, cell) pairs pop in a strict total order.
    using QueueEntry = std::pair<std::int64_t, int>;
    std::priority_queue<QueueEntry, std::vector<QueueEntry>, std::greater<QueueEntry>> queue;
    const int destination_cell = index(dx_grid, dy_grid);
    queue.push({0, destination_cell});
    distance[at(destination_cell)] = Fixed::zero();

    while (!queue.empty()) {
        const auto [current_raw, current_cell] = queue.top();
        queue.pop();
        const Fixed current_distance = Fixed::from_raw(current_raw);
        if (current_distance != distance[at(current_cell)]) continue;

        const int x = current_cell % grid_width_;
        const int y = current_cell / grid_width_;
        for (int direction = 0; direction < 4; ++direction) {
            const int neighbor_x = x + NEIGHBOR_X[direction];
            const int neighbor_y = y + NEIGHBOR_Y[direction];
            if (!is_walkable(neighbor_x, neighbor_y)) {
                continue;
            }

            const int neighbor_cell = index(neighbor_x, neighbor_y);
            const Fixed candidate_distance = current_distance + cost_at(neighbor_x, neighbor_y);
            if (candidate_distance < distance[at(neighbor_cell)]) {
                distance[at(neighbor_cell)] = candidate_distance;
                came_from[at(neighbor_cell)] = current_cell;
                queue.push({candidate_distance.raw(), neighbor_cell});
            }
        }
    }

    for (int y = 0; y < grid_height_; ++y) {
        for (int x = 0; x < grid_width_; ++x) {
            const int cell = index(x, y);
            if (x == dx_grid && y == dy_grid) {
                continue;
            }

            if (distance[at(cell)] == unreached) {
                continue;
            }

            const int next_cell = came_from[at(cell)];
            const int next_x = next_cell % grid_width_;
            const int next_y = next_cell / grid_width_;
            flow_field[at(cell)] = {
                static_cast<std::int8_t>(next_x - x),
                static_cast<std::int8_t>(next_y - y)
            };
        }
    }

    if (flow_field_cache_.size() >= MAX_CACHED_FLOW_FIELDS) {
        flow_field_cache_.erase(flow_field_cache_order_.front());
        flow_field_cache_order_.pop_front();
    }
    auto [inserted, was_inserted] = flow_field_cache_.emplace(destination, std::move(flow_field));
    (void)was_inserted;
    flow_field_cache_order_.push_back(destination);

    return &inserted->second;
}

GridStep Pathfinding::flow_direction(Fixed x, Fixed y, Fixed dx, Fixed dy) const {
    const int x_grid = to_grid_x(x);
    const int y_grid = to_grid_y(y);
    const int dx_grid = to_grid_x(dx);
    const int dy_grid = to_grid_y(dy);
    const GridStep nowhere{0, 0};
    if (!is_walkable(dx_grid, dy_grid)) {
        log_message("DEBUG: flow_direction destination not walkable at (%d,%d)\n", dx_grid, dy_grid);
        return nowhere;
    }

    const CachedFlowField* cached = ensure_flow_field(dx_grid, dy_grid);
    if (!cached) {
        return nowhere;
    }

    // A place too far off to have a cell has no way out to look for (and the number that says so
    // is the least there is: nothing may be added to it).
    constexpr int kNoCell = std::numeric_limits<int>::min();
    if (x_grid == kNoCell || y_grid == kNoCell) return nowhere;

    // A structure can finish on top of the engineer that built it. Let that unit
    // walk straight out by the shortest way, however deep inside it stands,
    // while keeping the structure unavailable to normal routes.
    if (!is_walkable(x_grid, y_grid)) {
        constexpr int MAX_ESCAPE_CELLS = 16;
        for (int distance = 1; distance <= MAX_ESCAPE_CELLS; ++distance) {
            for (int direction = 0; direction < 4; ++direction) {
                const int neighbor_x = x_grid + NEIGHBOR_X[direction] * distance;
                const int neighbor_y = y_grid + NEIGHBOR_Y[direction] * distance;
                if (!is_walkable(neighbor_x, neighbor_y)) {
                    continue;
                }
                const CachedDirection neighbor_direction = (*cached)[at(index(neighbor_x, neighbor_y))];
                if (neighbor_direction.x != 0 || neighbor_direction.y != 0) {
                    return {NEIGHBOR_X[direction], NEIGHBOR_Y[direction]};
                }
            }
        }
        return nowhere;
    }

    const CachedDirection direction = (*cached)[at(index(x_grid, y_grid))];
    return {direction.x, direction.y};
}

bool Pathfinding::has_line_of_sight(Fixed sx, Fixed sy, Fixed dx, Fixed dy) const {
    int x = to_grid_x(sx);
    int y = to_grid_y(sy);
    const int destination_x = to_grid_x(dx);
    const int destination_y = to_grid_y(dy);
    if (!is_walkable(x, y) || !is_walkable(destination_x, destination_y)) {
        return false;
    }

    // Both ends are inside the grid (they are in walkable cells), so every number here is small.
    const std::int64_t ray_x = (dx - sx).raw();
    const std::int64_t ray_y = (dy - sy).raw();
    const int step_x = ray_x > 0 ? 1 : (ray_x < 0 ? -1 : 0);
    const int step_y = ray_y > 0 ? 1 : (ray_y < 0 ? -1 : 0);

    // How far (in raw units along its own axis) the ray must go to its first grid line.
    const auto first_line = [this](int cell, int step, Fixed origin, Fixed start) {
        const Fixed boundary = origin + Fixed::from_int(cell + (step > 0 ? 1 : 0)) * cell_size_;
        return magnitude((boundary - start).raw());
    };
    Crossing next_x, next_y;
    if (step_x != 0) next_x = {false, first_line(x, step_x, origin_x_, sx), magnitude(ray_x)};
    if (step_y != 0) next_y = {false, first_line(y, step_y, origin_y_, sy), magnitude(ray_y)};

    while (x != destination_x || y != destination_y) {
        // An endpoint on a grid boundary belongs to its destination cell.
        // Do not step past that cell while the other axis catches up.
        if (x == destination_x) next_x.never = true;
        if (y == destination_y) next_y.never = true;
        if (next_x.never && next_y.never) return false;   // cannot get there along this ray
        const int order = compare(next_x, next_y);
        if (order < 0) {
            x += step_x;
            next_x.numerator += static_cast<std::uint64_t>(cell_size_.raw());
        } else if (order > 0) {
            y += step_y;
            next_y.numerator += static_cast<std::uint64_t>(cell_size_.raw());
        } else {
            // Exactly through a corner: both cells beside it must be open.
            if (!is_walkable(x + step_x, y) || !is_walkable(x, y + step_y)) {
                return false;
            }
            x += step_x;
            y += step_y;
            next_x.numerator += static_cast<std::uint64_t>(cell_size_.raw());
            next_y.numerator += static_cast<std::uint64_t>(cell_size_.raw());
        }

        if (!is_walkable(x, y)) {
            return false;
        }
    }

    return true;
}

void Pathfinding::clear_cache() {
    flow_field_cache_.clear();
    flow_field_cache_order_.clear();
}

std::size_t Pathfinding::cached_flow_field_bytes() const {
    return flow_field_cache_.size() * walkable_.size() * sizeof(CachedDirection);
}

} // namespace rts
