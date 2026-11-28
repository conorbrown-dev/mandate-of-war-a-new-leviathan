// Pathfinding in fixed-point (S16), measured against the floating-point original.
// The old cell lookup, line of sight, A* and flow field are kept below as the reference.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <queue>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "mow/sim/bytes.hpp"
#include "mow/sim/rng.hpp"
#include "pathfinding/pathfinding.hpp"
#include "simulation/number_types.hpp"
#include "test_framework.hpp"
#include "fx.hpp"

using namespace rts;

namespace {

void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

constexpr int kSide = 64;
constexpr float kCell = 125.0f;
constexpr float kOrigin = -4000.0f;
constexpr int kStepX[] = {0, 0, -1, 1};
constexpr int kStepY[] = {-1, 1, 0, 0};

// A float place as the grid is asked about it: rounded down, as the grid always rounded it.
Fixed at(float value) { return fx_floor(value); }
Pathfinding make_grid(int side, float cell, float origin) {
    return Pathfinding(side, side, fx(cell), fx(origin), fx(origin));
}
bool sees(const Pathfinding& grid, float sx, float sy, float dx, float dy) {
    return grid.has_line_of_sight(at(sx), at(sy), at(dx), at(dy));
}
std::vector<GridPoint> route(const Pathfinding& grid, float sx, float sy, float dx, float dy) {
    return grid.find_path(at(sx), at(sy), at(dx), at(dy));
}

struct Reference {
    std::vector<bool> walkable = std::vector<bool>(kSide * kSide, true);
    std::vector<float> cost = std::vector<float>(kSide * kSide, 1.0f);

    static int cell(float value) {
        return static_cast<int>(std::floor((static_cast<double>(value) - kOrigin) / static_cast<double>(kCell)));
    }
    bool open(int x, int y) const { return x >= 0 && x < kSide && y >= 0 && y < kSide && walkable[y * kSide + x]; }

    bool line_of_sight(float sx, float sy, float dx, float dy) const {
        int x = cell(sx), y = cell(sy);
        const int tx = cell(dx), ty = cell(dy);
        if (!open(x, y) || !open(tx, ty)) return false;
        const double rx = static_cast<double>(dx) - sx, ry = static_cast<double>(dy) - sy;
        const int step_x = rx > 0 ? 1 : (rx < 0 ? -1 : 0), step_y = ry > 0 ? 1 : (ry < 0 ? -1 : 0);
        const double never = std::numeric_limits<double>::infinity();
        double next_x = step_x == 0 ? never : (kOrigin + (x + (step_x > 0 ? 1 : 0)) * static_cast<double>(kCell) - sx) / rx;
        double next_y = step_y == 0 ? never : (kOrigin + (y + (step_y > 0 ? 1 : 0)) * static_cast<double>(kCell) - sy) / ry;
        const double delta_x = step_x == 0 ? never : kCell / std::abs(rx);
        const double delta_y = step_y == 0 ? never : kCell / std::abs(ry);
        while (x != tx || y != ty) {
            if (x == tx) next_x = never;
            if (y == ty) next_y = never;
            if (next_x < next_y) { x += step_x; next_x += delta_x; }
            else if (next_y < next_x) { y += step_y; next_y += delta_y; }
            else {
                if (!open(x + step_x, y) || !open(x, y + step_y)) return false;
                x += step_x; y += step_y; next_x += delta_x; next_y += delta_y;
            }
            if (!open(x, y)) return false;
        }
        return true;
    }

    // Returns the cells of the old A*'s path, start to goal, empty when there is none.
    std::vector<int> astar(int start, int goal) const {
        struct Node { int at; float g, f; };
        struct Later {
            bool operator()(const Node& a, const Node& b) const {
                if (a.f != b.f) return a.f > b.f;
                if (a.g != b.g) return a.g > b.g;
                return a.at > b.at;
            }
        };
        const auto h = [goal](int at) {
            return static_cast<float>(std::abs(at % kSide - goal % kSide) + std::abs(at / kSide - goal / kSide)) * 0.25f;
        };
        std::vector<float> g(kSide * kSide, std::numeric_limits<float>::infinity());
        std::vector<int> from(kSide * kSide, -1);
        std::vector<bool> done(kSide * kSide, false);
        std::priority_queue<Node, std::vector<Node>, Later> queue;
        g[start] = 0;
        queue.push({start, 0, h(start)});
        while (!queue.empty()) {
            const Node node = queue.top();
            queue.pop();
            if (done[node.at] || node.g != g[node.at]) continue;
            if (node.at == goal) {
                std::vector<int> path;
                for (int at = goal; at != -1; at = from[at]) path.push_back(at);
                std::reverse(path.begin(), path.end());
                return path;
            }
            done[node.at] = true;
            for (int d = 0; d < 4; ++d) {
                const int x = node.at % kSide + kStepX[d], y = node.at / kSide + kStepY[d];
                if (!open(x, y) || done[y * kSide + x]) continue;
                const int to = y * kSide + x;
                const float candidate = node.g + cost[to];
                if (candidate < g[to]) {
                    g[to] = candidate;
                    from[to] = node.at;
                    queue.push({to, candidate, candidate + h(to)});
                }
            }
        }
        return {};
    }

    double path_cost(const std::vector<int>& path) const {
        double total = 0;
        for (size_t i = 1; i < path.size(); ++i) total += cost[path[i]];
        return total;
    }
};

// The same random world in both. `costs`: whether cells also get road and rough-ground costs.
void scatter(mow::sim::Pcg32& rng, Pathfinding& grid, Reference& reference, int blocked_percent, bool costs) {
    for (int y = 0; y < kSide; ++y) {
        for (int x = 0; x < kSide; ++x) {
            if (static_cast<int>(rng.bounded(100)) < blocked_percent) {
                grid.set_cell(x, y, false);
                reference.walkable[y * kSide + x] = false;
            } else if (costs) {
                const float choices[] = {0.25f, 0.68f, 1.0f, 2.0f, 4.0f};
                const float value = choices[rng.bounded(5)];
                grid.set_traversal_cost(x, y, fx(value));
                reference.cost[y * kSide + x] = value;
            }
        }
    }
}

float anywhere(mow::sim::Pcg32& rng) {
    return kOrigin + static_cast<float>(rng.bounded(kSide * 125 * 256)) / 256.0f;
}

std::vector<int> cells_of(const Pathfinding& grid, const std::vector<GridPoint>& path) {
    std::vector<int> cells;
    for (const auto& point : path) cells.push_back(grid.to_grid_y(point.second) * kSide + grid.to_grid_x(point.first));
    return cells;
}

}  // namespace

TEST(a_point_on_or_beside_a_cell_edge_is_in_the_cell_an_exact_division_gives) {
    // The exact cell, found by comparing with the grid lines themselves (every one an exact
    // float). No division, so nothing rounds. The old double formula is NOT exact here: a hair
    // below the line at zero, value + 4000 rounds to 4000 and lands one cell too high.
    const auto exact_cell = [](float value, float origin) {
        int cell = static_cast<int>(std::floor((value - origin) / kCell));
        while (value < origin + static_cast<float>(cell) * kCell) --cell;
        while (value >= origin + static_cast<float>(cell + 1) * kCell) ++cell;
        return cell;
    };
    const Pathfinding grid = make_grid(kSide, kCell, kOrigin);
    for (int line = 0; line <= kSide; ++line) {
        const float edge = kOrigin + static_cast<float>(line) * kCell;
        // The nearest floats on each side of the line, which near zero are far closer to it
        // than 1/65536: rounding to the nearest Fixed would push them across.
        for (const float value : {std::nextafter(edge, -1.0e9f), edge, std::nextafter(edge, 1.0e9f), edge - 0.001f, edge + 0.001f}) {
            check(grid.to_grid_x(at(value)) == exact_cell(value, kOrigin), "the exact cell");
            check(grid.to_grid_y(at(value)) == exact_cell(value, kOrigin), "and on the other axis");
            if (std::abs(value) > 0.001f) check(grid.to_grid_x(at(value)) == Reference::cell(value), "away from zero the old formula agrees");
        }
    }
    const Pathfinding centred = make_grid(320, 125.0f, -20000.0f);
    for (const float value : {-1.0e-7f, -1.0e-20f, 0.0f, 1.0e-20f, -124.99999f, -125.0f, 19999.998f, -20000.0f, -20000.002f}) {
        check(centred.to_grid_x(at(value)) == exact_cell(value, -20000.0f), "around zero and the map's edges");
    }
    check(centred.to_grid_x(at(-1.0e-20f)) == 159 && centred.to_grid_x(at(0.0f)) == 160, "a hair below the middle line is below it");
    check(grid.to_grid_x(at(std::numeric_limits<float>::quiet_NaN())) == std::numeric_limits<int>::min() &&
              grid.to_grid_x(at(std::numeric_limits<float>::infinity())) == std::numeric_limits<int>::min() &&
              grid.to_grid_x(at(-std::numeric_limits<float>::infinity())) == std::numeric_limits<int>::min(),
          "no cell for a position that is not a number");
    check(grid.to_grid_x(at(1.0e30f)) == std::numeric_limits<int>::min() && !grid.is_walkable(grid.to_grid_x(at(1.0e30f)), 0),
          "absurdly far has no cell, as before");
}

TEST(line_of_sight_matches_the_floating_point_original_over_random_rays) {
    mow::sim::Pcg32 rng(16, 1);
    int seen = 0, blocked = 0;
    for (int world = 0; world < 6; ++world) {
        Pathfinding grid = make_grid(kSide, kCell, kOrigin);
        Reference reference;
        scatter(rng, grid, reference, 2 + world * 3, false);
        for (int ray = 0; ray < 5000; ++ray) {
            const float sx = anywhere(rng), sy = anywhere(rng);
            // Half long rays, half short ones, so both clear and blocked answers are common.
            const float dx = ray % 2 ? anywhere(rng) : sx + static_cast<float>(rng.bounded(1200)) - 600.0f;
            const float dy = ray % 2 ? anywhere(rng) : sy + static_cast<float>(rng.bounded(1200)) - 600.0f;
            const bool expected = reference.line_of_sight(sx, sy, dx, dy);
            if (sees(grid, sx, sy, dx, dy) != expected) {
                throw std::runtime_error("line of sight differs: " + std::to_string(sx) + "," + std::to_string(sy) + " to " +
                                         std::to_string(dx) + "," + std::to_string(dy));
            }
            (expected ? seen : blocked) += 1;
        }
    }
    check(seen > 3000 && blocked > 3000, "the sample really contains both answers");
}

TEST(line_of_sight_treats_an_exact_corner_as_a_corner_and_a_near_miss_as_a_side) {
    // Cells are 125 m from the origin: cell (c, r) covers [c*125, (c+1)*125).
    const auto grid_with = [](std::initializer_list<std::pair<int, int>> walls) {
        Pathfinding grid = make_grid(8, 125.0f, 0.0f);
        for (const auto& [x, y] : walls) grid.set_cell(x, y, false);
        return grid;
    };
    // From the centre of (0,0) to the centre of (1,1): straight through the shared corner.
    check(sees(grid_with({}), 62.5f, 62.5f, 187.5f, 187.5f), "open corner");
    check(!sees(grid_with({{1, 0}}), 62.5f, 62.5f, 187.5f, 187.5f), "a wall on one side of the corner blocks it");
    check(!sees(grid_with({{0, 1}}), 62.5f, 62.5f, 187.5f, 187.5f), "so does a wall on the other");
    // One 1/256 m lower at the far end: the ray crosses x = 125 first, through (1,0) only.
    check(sees(grid_with({{0, 1}}), 62.5f, 62.5f, 187.5f, 187.5f - 1.0f / 256.0f), "a near miss does not touch the far side");
    check(!sees(grid_with({{1, 0}}), 62.5f, 62.5f, 187.5f, 187.5f - 1.0f / 256.0f), "but it does go through this one");
    check(sees(grid_with({{1, 0}}), 62.5f, 62.5f, 187.5f - 1.0f / 256.0f, 187.5f), "and the mirror image");
}

TEST(paths_on_plain_ground_are_the_same_cells_the_floating_point_original_chose) {
    mow::sim::Pcg32 rng(16, 2);
    int found = 0;
    for (int world = 0; world < 8; ++world) {
        Pathfinding grid = make_grid(kSide, kCell, kOrigin);
        Reference reference;
        scatter(rng, grid, reference, 5 + world * 4, false);
        for (int trip = 0; trip < 40; ++trip) {
            const float sx = anywhere(rng), sy = anywhere(rng), dx = anywhere(rng), dy = anywhere(rng);
            if (!reference.open(Reference::cell(sx), Reference::cell(sy)) || !reference.open(Reference::cell(dx), Reference::cell(dy))) continue;
            const auto expected = reference.astar(Reference::cell(sy) * kSide + Reference::cell(sx),
                                                  Reference::cell(dy) * kSide + Reference::cell(dx));
            check(cells_of(grid, route(grid, sx, sy, dx, dy)) == expected, "the same path, cell for cell");
            found += expected.empty() ? 0 : 1;
        }
    }
    check(found > 100, "plenty of real paths were compared");
}

TEST(paths_over_roads_and_rough_ground_cost_what_the_floating_point_original_paid) {
    mow::sim::Pcg32 rng(16, 3);
    int compared = 0, identical = 0;
    for (int world = 0; world < 8; ++world) {
        Pathfinding grid = make_grid(kSide, kCell, kOrigin);
        Reference reference;
        scatter(rng, grid, reference, 10, true);
        for (int trip = 0; trip < 40; ++trip) {
            const float sx = anywhere(rng), sy = anywhere(rng), dx = anywhere(rng), dy = anywhere(rng);
            if (!reference.open(Reference::cell(sx), Reference::cell(sy)) || !reference.open(Reference::cell(dx), Reference::cell(dy))) continue;
            const auto expected = reference.astar(Reference::cell(sy) * kSide + Reference::cell(sx),
                                                  Reference::cell(dy) * kSide + Reference::cell(dx));
            const auto got = cells_of(grid, route(grid, sx, sy, dx, dy));
            check(got.empty() == expected.empty(), "reachable in both or neither");
            if (expected.empty()) continue;
            // 0.68 is 0.679993 in Fixed, so routes may differ between equals; they may not be dearer.
            check(std::abs(reference.path_cost(got) - reference.path_cost(expected)) < 0.01, "a route as cheap as the old one");
            for (size_t i = 1; i < got.size(); ++i) {
                const int step = std::abs(got[i] - got[i - 1]);
                check(step == 1 || step == kSide, "one square at a time");
            }
            ++compared;
            identical += got == expected ? 1 : 0;
        }
    }
    check(compared > 150, "plenty of real paths were compared");
    check(identical * 100 >= compared * 80, "and most are the very same route");
}

TEST(a_flow_field_leads_every_reachable_cell_to_the_goal_by_a_cheapest_route) {
    mow::sim::Pcg32 rng(16, 4);
    Pathfinding grid = make_grid(kSide, kCell, kOrigin);
    Reference reference;
    scatter(rng, grid, reference, 18, false);
    int goal_x = 31, goal_y = 29;
    while (!reference.open(goal_x, goal_y)) ++goal_x;
    const auto field = grid.generate_flow_field(grid.to_world_x(goal_x), grid.to_world_y(goal_y));
    int reachable = 0;
    for (int start = 0; start < kSide * kSide; ++start) {
        if (!reference.walkable[start] || start == goal_y * kSide + goal_x) continue;
        const auto best = reference.astar(start, goal_y * kSide + goal_x);
        const auto [fx, fy] = field[start];
        check((fx == 0 && fy == 0) == best.empty(), "an arrow exactly where there is a way");
        if (best.empty()) continue;
        ++reachable;
        int at = start, steps = 0;
        while (at != goal_y * kSide + goal_x && steps <= kSide * kSide) {
            const auto [ax, ay] = field[at];
            at += ay * kSide + ax;
            check(reference.walkable[at], "an arrow never points into a wall");
            ++steps;
        }
        check(steps == static_cast<int>(best.size()) - 1, "following the arrows is as short as the best path");
    }
    check(reachable > 2000, "most of the map was checked");
}

TEST(blocking_a_circle_covers_the_cells_the_floating_point_rule_covered) {
    for (const float radius : {0.0f, 1.0f, 124.0f, 125.0f, 126.0f, 250.0f, 500.0f, 901.0f, 3000.0f}) {
        Pathfinding grid = make_grid(kSide, kCell, kOrigin);
        grid.block_world_area(at(12.0f), at(-7.0f), fx_up(radius));
        const int cx = Reference::cell(12.0f), cy = Reference::cell(-7.0f);
        const int reach = std::max(0, static_cast<int>(std::ceil(radius / kCell)));
        for (int y = 0; y < kSide; ++y) {
            for (int x = 0; x < kSide; ++x) {
                const bool inside = std::abs(x - cx) <= reach && std::abs(y - cy) <= reach &&
                    std::hypot(static_cast<float>(x - cx), static_cast<float>(y - cy)) <= static_cast<float>(reach) + 0.01f;
                check(grid.is_walkable(x, y) == !inside, "the same cells");
            }
        }
    }
}

TEST(blocking_a_footprint_covers_the_cells_the_floating_point_rule_covered) {
    mow::sim::Pcg32 rng(16, 6);
    for (int trial = 0; trial < 600; ++trial) {
        // Quarter metres are exact in float, so the old float arithmetic had nothing to round.
        // Some centres and sizes are chosen to put an edge exactly on a grid line, some off the map.
        const float x = static_cast<float>(static_cast<int>(rng.bounded(48000)) - 24000) * 0.25f * (trial % 7 == 0 ? 3.0f : 1.0f);
        const float y = static_cast<float>(static_cast<int>(rng.bounded(48000)) - 24000) * 0.25f;
        const float half_x = trial % 3 == 0 ? 62.5f : static_cast<float>(rng.bounded(2000)) * 0.25f;
        const float half_y = trial % 5 == 0 ? 0.0f : static_cast<float>(rng.bounded(2000)) * 0.25f;
        Pathfinding grid = make_grid(kSide, kCell, kOrigin);
        grid.block_world_rectangle(fx(x), fx(y), fx(half_x), fx(half_y));
        const int low_x = Reference::cell(x - half_x - kCell * 0.5f), high_x = Reference::cell(x + half_x + kCell * 0.5f);
        const int low_y = Reference::cell(y - half_y - kCell * 0.5f), high_y = Reference::cell(y + half_y + kCell * 0.5f);
        for (int row = 0; row < kSide; ++row) {
            for (int column = 0; column < kSide; ++column) {
                const bool inside = column >= low_x && column <= high_x && row >= low_y && row <= high_y;
                check(grid.is_walkable(column, row) == !inside, "the same cells");
            }
        }
    }
}

TEST(a_pathfinding_grid_round_trips_as_integers) {
    mow::sim::Pcg32 rng(16, 5);
    Pathfinding a = make_grid(kSide, kCell, kOrigin);
    Reference unused;
    scatter(rng, a, unused, 20, true);
    mow::sim::ByteWriter out;
    a.write(out);
    Pathfinding b(1, 1);
    mow::sim::ByteReader in(out.data());
    check(b.read(in) && in.remaining() == 0, "read what was written");
    mow::sim::ByteWriter again;
    b.write(again);
    check(again.data() == out.data(), "and it writes back byte for byte");
    check(route(a, -3900.0f, -3900.0f, 3900.0f, 3900.0f) == route(b, -3900.0f, -3900.0f, 3900.0f, 3900.0f),
          "the loaded grid routes the same way");
}

// The radius is turned into whole cells without adding to it first: the longest radius there is
// closes the whole grid (adding a cell to it overflowed, and closed one cell), and a point too far
// off to have a cell closes nothing.
TEST(blocking_with_the_longest_radius_or_from_nowhere_does_not_overflow) {
    const auto open_cells = [](const Pathfinding& grid) {
        int open = 0;
        for (int y = 0; y < kSide; ++y) {
            for (int x = 0; x < kSide; ++x) open += grid.is_walkable(x, y) ? 1 : 0;
        }
        return open;
    };
    Pathfinding everything = make_grid(kSide, kCell, kOrigin);
    everything.block_world_area(Fixed::zero(), Fixed::zero(), Fixed::max());
    check(open_cells(everything) == 0, "a radius longer than any map closes all of it");
    Pathfinding nowhere = make_grid(kSide, kCell, kOrigin);
    nowhere.block_world_area(Fixed::max(), Fixed::zero(), Fixed::max());
    nowhere.block_world_area(Fixed::zero(), Fixed::min(), Fixed::from_int(500));
    check(open_cells(nowhere) == kSide * kSide, "a point with no cell closes nothing");
}

// A unit too far off to have a cell (a hand-made save can put one there) has no way anywhere. Asked
// from there, the search for the way out of a building added -1 to the number that means "no cell".
// A plain build wraps round to the right answer; UndefinedBehaviorSanitizer stops at it.
TEST(a_way_is_not_looked_for_from_a_place_with_no_cell) {
    const Pathfinding grid = make_grid(kSide, kCell, kOrigin);
    for (const auto& [x, y] : {std::pair{Fixed::max(), Fixed::zero()}, std::pair{Fixed::zero(), Fixed::min()},
                               std::pair{Fixed::min(), Fixed::max()}}) {
        const GridStep step = grid.flow_direction(x, y, Fixed::zero(), Fixed::zero());
        check(step.first == 0 && step.second == 0, "there is no step to take");
    }
}
