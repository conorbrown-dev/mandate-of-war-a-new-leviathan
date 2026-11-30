// The size of the navigation grids, pinned (S24b-3 5A1). The number of cells is ceil(extent /
// cell), which gains or loses a cell if either side is rounded first, so every shipped map size,
// every layout the AI plays on and the sizes the tests and tools use are written out here, with the
// cells the finished world leaves open and the cells a road makes cheaper.
#include <cstdint>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string>

#include "bridge/debug_access.hpp"
#include "bridge/arguments.hpp"
#include "content/file_host_io.hpp"
#include "content/scenario_loader.hpp"
#include "content/skirmish.hpp"
#include "simulation/simulation.hpp"
#include "fx.hpp"
#include "test_framework.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {

struct Grid {
    int width = 0, height = 0;
    std::int64_t cell = 0, west = 0, east = 0, north = 0, south = 0;
};

Grid grid_of(const Pathfinding& grid) {
    Grid out;
    out.cell = grid.cell_extent().raw();
    out.west = grid.west_centre().raw();
    out.east = grid.east_centre().raw();
    out.north = grid.north_centre().raw();
    out.south = grid.south_centre().raw();
    out.width = static_cast<int>((out.east - out.west) / out.cell) + 1;
    out.height = static_cast<int>((out.south - out.north) / out.cell) + 1;
    return out;
}

// FNV-1a over what every cell is, in row order.
struct Cells {
    std::uint64_t open = 1469598103934665603ULL, cost = 1469598103934665603ULL;
    int open_count = 0, cheap_count = 0;
};

Cells cells_of(const Pathfinding& grid) {
    const auto add = [](std::uint64_t& hash, std::uint64_t value) {
        for (int byte = 0; byte < 8; ++byte) {
            hash ^= (value >> (byte * 8)) & 255u;
            hash *= 1099511628211ULL;
        }
    };
    const Grid size = grid_of(grid);
    Cells out;
    for (int y = 0; y < size.height; ++y) {
        for (int x = 0; x < size.width; ++x) {
            const bool open = grid.is_walkable(x, y);
            const std::int64_t cost = grid.traversal_cost(x, y).raw();
            add(out.open, open ? 1u : 0u);
            add(out.cost, static_cast<std::uint64_t>(cost));
            if (open) ++out.open_count;
            if (cost < Fixed::kOneRaw) ++out.cheap_count;
        }
    }
    return out;
}

std::string describe(const Grid& g, const Cells& land, const Cells& sea) {
    char text[400];
    std::snprintf(text, sizeof(text), "%dx%d cell=%lld w=%lld e=%lld n=%lld s=%lld land=%d %016llx cheap=%d %016llx sea=%d %016llx",
                  g.width, g.height, static_cast<long long>(g.cell), static_cast<long long>(g.west), static_cast<long long>(g.east),
                  static_cast<long long>(g.north), static_cast<long long>(g.south), land.open_count,
                  static_cast<unsigned long long>(land.open), land.cheap_count, static_cast<unsigned long long>(land.cost),
                  sea.open_count, static_cast<unsigned long long>(sea.open));
    return text;
}

// Both grids of a finished world, as one line. The naval grid is always the same size.
std::string describe(Simulation& simulation) {
    const Grid land = grid_of(test_access(simulation).pathfinding()), sea = grid_of(test_access(simulation).naval_pathfinding());
    if (land.width != sea.width || land.height != sea.height || land.cell != sea.cell || land.west != sea.west ||
        land.north != sea.north) {
        throw std::runtime_error("the land and sea grids differ in shape");
    }
    return describe(land, cells_of(test_access(simulation).pathfinding()), cells_of(test_access(simulation).naval_pathfinding()));
}

void expect(const std::string& actual, const std::string& wanted, const std::string& what) {
    if (actual != wanted) throw std::runtime_error(what + ": got [" + actual + "]");
}

}  // namespace

// Broken Strait is the AI's large-map layout; the game offers it at these five sizes.
TEST(nav_grid_of_broken_strait_at_every_shipped_size) {
    content::install_file_host_io();
    struct Row { int km; const char* wanted; };
    const Row rows[] = {
        {5, "320x320 cell=1024000 w=-163328000 e=163328000 n=-163328000 s=163328000 land=67827 8a6b13b0a174ef42 cheap=7392 16f6f2ae033f0847 sea=34304 d6e20e5bf88ca383"},
        {10, "320x320 cell=2048000 w=-326656000 e=326656000 n=-326656000 s=326656000 land=67715 5bf18e758655b162 cheap=5403 5f69a9c22db37ef8 sea=34304 d6e20e5bf88ca383"},
        {20, "320x320 cell=4096000 w=-653312000 e=653312000 n=-653312000 s=653312000 land=67821 e1e59bf354518ac2 cheap=4528 3d0d389ef20c575b sea=34304 d6e20e5bf88ca383"},
        {40, "320x320 cell=8192000 w=-1306624000 e=1306624000 n=-1306624000 s=1306624000 land=67187 4148a5663ed252e2 cheap=6391 53140649df6af774 sea=34304 d6e20e5bf88ca383"},
        {80, "320x320 cell=16384000 w=-2613248000 e=2613248000 n=-2613248000 s=2613248000 land=66256 e87f12cb9aa09383 cheap=5671 5d5596c8904803ec sea=34304 d6e20e5bf88ca383"},
    };
    std::string all;
    for (const Row& row : rows) {
        ScenarioDefinition definition;
        const std::string problem = content::load_scenario("data/scenarios/broken_strait/scenario.json", definition,
                                                           static_cast<double>(row.km) / 40.0);
        if (!problem.empty()) throw std::runtime_error(problem);
        Simulation simulation;
        const std::string refused = simulation.build_world(definition);
        if (!refused.empty()) throw std::runtime_error(refused);
        const std::string actual = describe(simulation);
        if (actual != row.wanted) all += "\n" + std::to_string(row.km) + " km: " + actual;
    }
    if (!all.empty()) throw std::runtime_error("changed:" + all);
}

TEST(nav_grid_of_the_default_theatre_and_the_skirmish) {
    {
        Simulation simulation;
        expect(describe(simulation), "320x320 cell=65536 w=-10452992 e=10452992 n=-10452992 s=10452992 land=102400 38b3509ea4ca0383 cheap=0 c2082c47f5f20383 sea=102400 38b3509ea4ca0383", "the default theatre");
    }
    Simulation simulation;
    Skirmish skirmish(simulation);
    if (!skirmish.load("godot/project/scenarios/two_landmass_skirmish.json")) throw std::runtime_error(skirmish.error());
    expect(describe(simulation), "320x320 cell=65536 w=-10452992 e=10452992 n=-10452992 s=10452992 land=67600 888531d3195e3283 cheap=0 c2082c47f5f20383 sea=34800 442acdb7dc1ed483", "the two-landmass skirmish");
}

// The sizes the tests, tools and benchmarks set, and ones that do not divide evenly. With nothing
// built every cell is open, so the open cells of the first row and column are the grid's size.
TEST(nav_grid_dimensions_at_sizes_that_do_and_do_not_divide) {
    struct Row { float width, height; int columns, rows; };
    const Row sizes[] = {
        {1.0f, 1.0f, 1, 1},
        {319.0f, 319.0f, 319, 319},
        {320.0f, 320.0f, 320, 320},
        {319.5f, 100.25f, 320, 101},
        {321.0f, 321.0f, 320, 320},
        {333.0f, 100.0f, 320, 97},
        {1000.0f, 1000.0f, 320, 320},
        {1000.5f, 500.25f, 320, 160},
        {4000.0f, 4000.0f, 320, 320},
        {5000.0f, 5000.0f, 320, 320},
        {6000.0f, 6000.0f, 320, 320},
        {8000.0f, 8000.0f, 320, 320},
        {10000.0f, 10000.0f, 320, 320},
        {10243.0f, 5121.0f, 320, 160},
        {12345.0f, 6789.0f, 320, 176},
        {6789.0f, 12345.0f, 176, 320},
        {20000.0f, 20000.0f, 320, 320},
        {36001.0f, 36001.0f, 320, 320},
        {40000.0f, 20000.0f, 320, 160},
        {40000.0f, 40000.0f, 320, 320},
        {40000.0f, 125.0f, 320, 1},
        {40000.0f, 126.0f, 320, 2},
        {80000.0f, 80000.0f, 320, 320},
    };
    std::string all;
    for (const Row& size : sizes) {
        Simulation simulation;
        test_access(simulation).configure_world_size(fx(size.width), fx(size.height));
        const Pathfinding& grid = test_access(simulation).pathfinding();
        int columns = 0, rows = 0;
        while (columns < 2000 && grid.is_walkable(columns, 0)) ++columns;
        while (rows < 2000 && grid.is_walkable(0, rows)) ++rows;
        if (columns != size.columns || rows != size.rows) {
            all += "\n" + std::to_string(size.width) + " x " + std::to_string(size.height) + ": " + std::to_string(columns) +
                   "x" + std::to_string(rows);
        }
    }
    if (!all.empty()) throw std::runtime_error("changed:" + all);
}

// The grid is asked about the cell a position is IN: the position is rounded down, never to the
// nearest 1/65536. A hair on the water side of a coast is water, whoever asks.
TEST(grid_questions_about_a_position_round_it_down) {
    const auto check = [](bool ok, const char* what) {
        if (!ok) throw std::runtime_error(what);
    };
    Simulation simulation;
    // Land from x = 0 east, so the cells west of the line x = 0 are water.
    test_access(simulation).configure_theater_landmasses(fx(50.0f), fx(0.0f), fx(100.0f), fx(100.0f), fx(-150.0f), fx(0.0f), fx(10.0f), fx(10.0f));
    const float hair = -1.0e-20f;   // to the nearest 1/65536 this is 0, which is land
    check(fx(hair) == Fixed::zero() && fx_down(hair) < Fixed::zero(), "the two roundings differ here");
    // The host's question (src/bridge/arguments.hpp), which is where a number that is not Fixed yet arrives.
    check(bridge::is_land_position(simulation, 0.0f, 0.5f), "on the line is land");
    check(!bridge::is_land_position(simulation, hair, 0.5f), "a hair west of it is water");
    check(!simulation.is_land_position(fx_down(hair), fx(0.5f)) && simulation.is_land_position(fx(hair), fx(0.5f)),
          "the simulation is asked about the cell the position was rounded down into");
    // The nearest Fixed west of the line, which is where such a position is when it is rounded down.
    const Fixed west = fx_down(hair);
    check(test_access(simulation).create_faction_base(FactionId::ELITE_PRECISION, west, fx(0.5f)) == INVALID_ENTITY, "no base on that water");
    check(test_access(simulation).create_unit_with_type(west, fx(0.5f), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE) < 0,
          "no tank on that water");
    const int tank = test_access(simulation).create_unit_with_type(fx(5.0f), fx(0.5f), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
    check(tank > 0, "a tank on the land");
    check(!test_access(simulation).queue_unit_move_with_route(static_cast<EntityId>(tank), west, fx(0.5f), fx(5.0f), fx(0.5f)), "no move onto the water");
    const float no_number = std::numeric_limits<float>::quiet_NaN();
    const float endless = std::numeric_limits<float>::infinity();
    check(!bridge::is_land_position(simulation, no_number, 0.5f) && !bridge::is_land_position(simulation, 5.0f, endless), "not a place");
}

// A civilian area with a radius that is no radius closes nothing: not even the cell it stands in.
TEST(a_civilian_area_needs_a_real_radius) {
    const auto open_cells = [](float radius) {
        Simulation simulation;
        bridge::block_civilian_area(rts::bridge::debug_world(simulation), 0.5f, 0.5f, radius);
        int open = 0;
        for (int y = 0; y < 320; ++y) {
            for (int x = 0; x < 320; ++x) open += test_access(simulation).pathfinding().is_walkable(x, y) ? 1 : 0;
        }
        return open;
    };
    const int all = 320 * 320;
    const float no_number = std::numeric_limits<float>::quiet_NaN();
    const float endless = std::numeric_limits<float>::infinity();
    if (open_cells(no_number) != all || open_cells(endless) != all || open_cells(-endless) != all) {
        throw std::runtime_error("a radius that is not a number closed a cell");
    }
    if (open_cells(-1.0e-9f) != all || open_cells(-1.0f) != all) throw std::runtime_error("a negative radius closed a cell");
    if (open_cells(0.0f) != all - 1) throw std::runtime_error("a radius of nothing closes the one cell");
    if (open_cells(1.0e-9f) != all - 5) throw std::runtime_error("any radius reaches the neighbouring cells");
}
