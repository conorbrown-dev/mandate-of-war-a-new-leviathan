// The build grid (production/build_grid.hpp): structures snap to 31.25 m build cells on a 40 km
// theatre, may stand edge to edge, keep the height samples their earthworks will level to
// themselves, block units from the tick their own construction starts, and are levelled first when
// the ground needs it.

#include <algorithm>
#include <cstdlib>
#include <optional>
#include <queue>
#include <stdexcept>
#include <string>
#include <vector>

#include "map/heightfield_file.hpp"
#include "simulation/save_game.hpp"
#include "simulation/simulation.hpp"
#include "simulation/structure_sites.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

constexpr FactionId kSide = FactionId::ELITE_PRECISION;
constexpr uint8_t kOutpost = 0;
constexpr uint8_t kAirfield = 2;
constexpr float kSampleSpacing = 40000.0f / 319.0f;   // a 40 km theatre's height samples

// Flat west of column 100 (x < -7461), then rising 0.55 (earthworks) to column 160 (x 60), then 1.0
// (too steep to build on) to column 175 (x 1944), then flat again: under 7 km at the top.
std::string write_steps() {
    std::vector<float> data(320 * 320, 0.0f);
    std::vector<float> profile(320, 100.0f);
    for (int column = 101; column < 320; ++column) {
        const float slope = column <= 160 ? 0.55f : column <= 175 ? 1.0f : 0.0f;
        profile[column] = profile[column - 1] + kSampleSpacing * slope;
    }
    for (int row = 0; row < 320; ++row) {
        for (int column = 0; column < 320; ++column) data[row * 320 + column] = profile[column];
    }
    const std::string path = temp_file("build_grid_steps.json");
    write_heightfield(path, 320, 320, data);
    return path;
}

// A 40 km theatre: flat everywhere, or the steps above. The command post stands in the far corner.
struct Ground {
    Simulation simulation;
    EntityId post = INVALID_ENTITY;
    explicit Ground(bool steps = false, float width = 40000.0f) {
        simulation.start();
        test_access(simulation).enable_ai(false);
        test_access(simulation).configure_world_size(fx(width), fx(width));
        post = test_access(simulation).create_faction_base(kSide, fx(-0.475f * width), fx(-0.475f * width));
        if (steps) test_access(simulation).terrain().load_from_file(write_steps());
        fill();
        // Room on the line for every site a test queues at once.
        test_access(simulation).production_manager().production_lines().at(post).max_jobs = 64;
    }
    void fill() {
        auto& store = test_access(simulation).production_manager().storages().at(post).tactical;
        store.materials = {Amount::from_int(1000000), Amount::from_int(1000000), Amount::zero()};
        store.fuel = {Amount::from_int(1000000), Amount::from_int(1000000)};
    }
    construction::GridFootprint snap(float x, float y, uint8_t type = kOutpost) const {
        return simulation.snap_structure_site(type, fx(x), fx(y));
    }
    bool queue(const construction::GridFootprint& site, uint8_t type = kOutpost) {
        return test_access(simulation).queue_structure(post, kSide, type, site.x, site.y);
    }
    bool claimed(const construction::GridFootprint& site, uint8_t type = kOutpost) const {
        return simulation.structure_site_claimed(type, site.x, site.y);
    }
    bool walkable_at(Fixed x, Fixed y) {
        auto& ground = test_access(simulation).pathfinding();
        return ground.is_walkable(ground.to_grid_x(x), ground.to_grid_y(y));
    }
    const ConstructionQueueEntry* front() {
        const auto& queue = test_access(simulation).production_manager().production_lines().at(post).queue;
        return queue.empty() ? nullptr : &queue.front();
    }
    const SiteClaim* claim_at(Fixed x, Fixed y) {
        for (const SiteClaim& claim : test_access(simulation).sites().claims)
            if (claim.x == x && claim.y == y) return &claim;
        return nullptr;
    }
};

}  // namespace

// ---- Snapping ---------------------------------------------------------------------------------

TEST(the_build_cell_is_a_quarter_of_a_navigation_cell_and_footprints_are_whole_cells) {
    Ground flat;
    const construction::BuildGrid grid = flat.simulation.build_grid();
    check(grid.cell() == fx(31.25f) && grid.nav_cell == Fixed::from_int(125), "31.25 m build cells in 125 m navigation cells");
    check(grid.west == Fixed::from_int(-20000) && grid.north == Fixed::from_int(-20000), "anchored on the navigation grid's edges");
    const auto outpost = flat.snap(0.0f, 0.0f, kOutpost);
    check(outpost.cells_x == 2 && outpost.cells_y == 2 && outpost.half_x == fx(31.25f), "a 60 m outpost is 2 x 2 cells, 62.5 m");
    const auto airfield = flat.snap(0.0f, 0.0f, kAirfield);
    check(airfield.cells_x == 8 && airfield.cells_y == 24 && airfield.half_x == fx(125.0f) && airfield.half_y == fx(375.0f),
          "a 250 x 750 m airfield is exactly 8 x 24 cells");
    // Every fourth grid line is a navigation cell's edge.
    for (int k = -8; k <= 8; ++k) check(grid.line_x(4 * k) == grid.west + Fixed::from_int(125) * Fixed::from_int(k), "lines nest in nav cells");
    Ground small(false, 300.0f);
    check(small.simulation.build_grid().cell() == fx(0.25f), "a quarter metre on a small theatre");
    check(small.snap(0.0f, 0.0f).cells_x == 240, "where an outpost is 240 cells");
}

TEST(an_even_side_centres_on_a_grid_line_and_an_odd_side_on_a_cell_middle) {
    Ground flat;
    // Even (2 cells): the nearest line. -15480 is 4520 m from the west edge, 144.64 cells: line 145.
    const auto even = flat.snap(-15480.0f, -1490.0f);
    check(even.x == fx(-15468.75f) && even.y == fx(-1500.0f), "on the nearest lines");
    check(flat.simulation.snap_structure_site(kOutpost, even.x, even.y).x == even.x, "and a snapped site snaps to itself");
    // A point halfway between two lines goes east and south (a half is rounded up).
    check(flat.snap(-15484.375f, -1484.375f).x == fx(-15468.75f) && flat.snap(-15484.375f, -1484.375f).y == fx(-1468.75f),
          "halfway goes to the later line");
    // Odd (3 cells): on a 30 km theatre a cell is 23.4375 m and an outpost 3 cells, centred on a cell.
    Ground thirty(false, 30000.0f);
    const construction::BuildGrid grid = thirty.simulation.build_grid();
    check(grid.cell() == fx(23.4375f), "23.4375 m cells at 30 km");
    const auto odd = thirty.snap(100.0f, 100.0f);
    check(odd.cells_x == 3 && odd.cells_y == 3, "three cells each way");
    const std::int64_t cell = grid.cell_x(fx(100.0f));
    check(odd.x == grid.line_x(cell) + fx(23.4375f / 2.0f), "centred on the middle of the cell the point is in");
    for (const float inside : {grid.line_x(cell).raw() / 65536.0f + 0.001f, 100.0f, grid.line_x(cell + 1).raw() / 65536.0f - 0.001f})
        check(thirty.snap(inside, 100.0f).x == odd.x, "any point in the cell gives the same site");
}

TEST(snapping_takes_the_floor_so_negative_places_and_edges_are_one_cell) {
    Ground thirty(false, 30000.0f);
    // 0 is a grid line at 30 km (15000 m is 640 cells from the edge). Just west of it is the cell west.
    const auto west = thirty.snap(-0.001f, 0.0f), east = thirty.snap(0.001f, 0.0f), on = thirty.snap(0.0f, 0.0f);
    check(west.x == fx(-11.71875f) && east.x == fx(11.71875f) && on.x == east.x, "the floor: a line belongs to the cell east of it");
    check(thirty.snap(-0.001f, -0.001f).y == fx(-11.71875f), "and the same north and south");
    // Twice the same input, twice the same site.
    check(thirty.snap(-1234.567f, 987.654f).x == thirty.snap(-1234.567f, 987.654f).x, "one input, one site");
    // At the theatre's edge the site that hangs over it is refused; one cell in is not.
    Ground flat;
    const auto edge = flat.snap(-19999.0f, 0.0f);
    check(edge.x == fx(-20000.0f), "a point at the west edge snaps onto the edge line");
    check(!flat.simulation.validate_structure_placement(kOutpost, edge.x, edge.y), "a site that hangs over the edge is refused");
    const auto inside = flat.snap(-19960.0f, 0.0f);
    check(inside.x == fx(-19968.75f) && flat.simulation.validate_structure_placement(kOutpost, inside.x, inside.y), "one cell in is fine");
    const auto far_east = flat.snap(19999.0f, 0.0f);
    check(!flat.simulation.validate_structure_placement(kOutpost, far_east.x, far_east.y), "and so at the east edge");
}

// ---- Occupancy ----------------------------------------------------------------------------------

TEST(structures_may_stand_edge_to_edge_but_not_overlap) {
    Ground flat;
    const auto first = flat.snap(-15500.0f, -1500.0f);
    check(flat.queue(first), "the first outpost");
    const auto east = flat.snap(-15437.5f, -1500.0f);
    check(!flat.claimed(east) && flat.queue(east), "edge to edge east is allowed");
    const auto south = flat.snap(-15500.0f, -1437.5f);
    check(!flat.claimed(south) && flat.queue(south), "and edge to edge south");
    const auto corner = flat.snap(-15437.5f, -1437.5f);
    check(!flat.claimed(corner) && flat.queue(corner), "and corner to corner");
    const auto overlap = flat.snap(-15468.75f, -1500.0f);
    check(flat.claimed(overlap) && !flat.queue(overlap), "one cell over the first is refused");
    check(flat.claimed(first) && !flat.queue(first), "the same site again is refused");
    const auto airfield = flat.snap(-15000.0f, -1500.0f, kAirfield);
    check(flat.queue(airfield, kAirfield), "an airfield further east");
    const auto touching = flat.snap(fl(airfield.x - airfield.half_x) - 31.25f, -1500.0f);
    check(!flat.claimed(touching) && flat.queue(touching), "an outpost against the runway's side");
    check(flat.claimed(flat.snap(fl(airfield.x), fl(airfield.y + airfield.half_y))), "but not on the runway's end");
    // The command post holds every build cell its 56 x 42 m footprint touches.
    const Fixed post_x = flat.simulation.get_unit_x(flat.post), post_y = flat.simulation.get_unit_y(flat.post);
    check(flat.claimed(flat.snap(fl(post_x), fl(post_y))), "nothing on the command post");
}

TEST(ground_still_to_be_levelled_shares_no_height_sample) {
    Ground steps(true);
    // P is on the 0.55 slope, just east of the flat. Q is two footprints west, on the flat: they do
    // not touch, but both touch height sample column 100.
    const auto p = steps.snap(-7400.0f, 0.0f);
    const auto q = steps.snap(-7525.0f, 0.0f);
    const auto far = steps.snap(-7650.0f, 0.0f);
    const Terrain& terrain = test_access(steps.simulation).terrain();
    const auto span_p = terrain.sample_span(p.x, p.y, p.half_x, p.half_y);
    const auto span_q = terrain.sample_span(q.x, q.y, q.half_x, q.half_y);
    const auto span_far = terrain.sample_span(far.x, far.y, far.half_x, far.half_y);
    check(span_p.shares_with(span_q) && !span_p.shares_with(span_far), "the layout shares column 100 with Q only");
    const StructureSite ground_p = steps.simulation.assess_structure_site(kOutpost, p.x, p.y);
    const StructureSite ground_q = steps.simulation.assess_structure_site(kOutpost, q.x, q.y);
    check(ground_p.buildable && ground_p.earthworks && ground_q.buildable && !ground_q.earthworks, "P needs earthworks, Q none");

    check(steps.queue(p), "P is queued, its earthworks first");
    check(steps.claim_at(p.x, p.y) && steps.claim_at(p.x, p.y)->earthworks_pending, "its claim waits for them");
    check(steps.claimed(q) && !steps.queue(q), "Q shares a sample with ground still to be levelled: refused");
    check(!steps.claimed(far) && steps.queue(far), "a site that shares none is fine");

    // Once P's earthworks are done its claim no longer waits, and Q is refused only if it needs
    // earthworks of its own on the levelled ground.
    for (int tick = 0; tick < 20 * 120 && steps.claim_at(p.x, p.y)->earthworks_pending; ++tick) steps.simulation.step();
    check(!steps.claim_at(p.x, p.y)->earthworks_pending, "P's earthworks finish");
    const bool q_needs = steps.simulation.assess_structure_site(kOutpost, q.x, q.y, false, false).earthworks;
    check(steps.claimed(q) == q_needs, "then Q is refused only for earthworks of its own");
}

TEST(a_site_that_needs_earthworks_may_not_share_a_sample_with_any_structure) {
    Ground steps(true);
    const auto q = steps.snap(-7525.0f, 0.0f);
    const auto p = steps.snap(-7400.0f, 0.0f);
    check(steps.queue(q), "the flat site first, no earthworks");
    check(!steps.claim_at(q.x, q.y)->earthworks_pending, "nothing waits");
    check(steps.claimed(p) && !steps.queue(p), "a site needing earthworks beside it is refused");
    check(!steps.simulation.assess_structure_site(kOutpost, p.x, p.y).buildable, "and shown as refused");
}

// ---- Blocking -----------------------------------------------------------------------------------

TEST(a_structure_blocks_its_cells_from_the_tick_its_construction_starts) {
    Ground flat;
    const auto site = flat.snap(-15500.0f, -1500.0f);
    // The footprint runs from -15531.25 to -15468.75 (navigation cells 35 and 36) and -1531.25 to
    // -1468.75 (rows 147 and 148).
    const int tank = test_access(flat.simulation).create_unit_with_type(site.x, site.y, UnitType::ELITE_MAIN_BATTLE_TANK, kSide);
    check(tank > 0, "a tank stands on the site");
    check(flat.queue(site), "an outpost is queued");
    auto& ground = test_access(flat.simulation).pathfinding();
    check(ground.is_walkable(35, 147) && ground.is_walkable(36, 148), "nothing is blocked before construction starts");
    flat.simulation.step();   // the job's first tick
    check(flat.front() && flat.front()->done_ticks == 1, "construction has started and is not finished");
    for (int column : {35, 36}) for (int row : {147, 148}) check(!ground.is_walkable(column, row), "the cells under it are closed");
    check(ground.is_walkable(34, 147) && ground.is_walkable(37, 147) && ground.is_walkable(35, 146) && ground.is_walkable(35, 149),
          "and no cell beyond the footprint");
    const Fixed tank_x = flat.simulation.get_unit_x(static_cast<EntityId>(tank)), tank_y = flat.simulation.get_unit_y(static_cast<EntityId>(tank));
    check(flat.walkable_at(tank_x, tank_y), "the tank was moved off at once");
    check(mow::sim::abs(tank_x - site.x) >= site.half_x || mow::sim::abs(tank_y - site.y) >= site.half_y, "out of the footprint");
}

TEST(earthworks_come_first_and_the_pad_is_flat_when_the_structure_starts) {
    Ground steps(true);
    // Sites on the 0.55 slope, far enough apart that no two share a height sample.
    std::vector<construction::GridFootprint> sites;
    for (float x = -6000.0f; x <= -1500.0f; x += 1500.0f) {
        for (const float y : {-3000.0f, 1000.0f}) sites.push_back(steps.snap(x, y));
    }
    for (const auto& site : sites) {
        check(steps.simulation.assess_structure_site(kOutpost, site.x, site.y).earthworks, "every site needs earthworks");
        check(steps.queue(site), "and is queued");
    }
    // The line holds each site's earthworks immediately ahead of its structure.
    std::queue<ConstructionQueueEntry> queue = test_access(steps.simulation).production_manager().production_lines().at(steps.post).queue;
    check(queue.size() == sites.size() * 2, "two jobs for each site");
    for (const auto& site : sites) {
        const ConstructionQueueEntry earthworks = queue.front(); queue.pop();
        const ConstructionQueueEntry structure = queue.front(); queue.pop();
        check(earthworks.structure_type == EARTHWORKS_JOB && structure.structure_type == kOutpost &&
              earthworks.target_x == site.x && structure.target_x == site.x && structure.target_y == site.y, "earthworks, then the outpost");
    }
    std::size_t started = 0;
    bool walkable_while_levelling = true;
    for (int tick = 0; tick < 20 * 60 * 12 && started < sites.size(); ++tick) {
        steps.simulation.step();
        const ConstructionQueueEntry* front = steps.front();
        if (!front) break;
        const SiteClaim* claim = steps.claim_at(front->target_x, front->target_y);
        check(claim != nullptr, "every job has its claim");
        if (front->structure_type == EARTHWORKS_JOB) {
            walkable_while_levelling = walkable_while_levelling && steps.walkable_at(front->target_x, front->target_y) &&
                                       claim->earthworks_pending;
            continue;
        }
        if (front->done_ticks != 1) continue;
        // The structure's first tick: its ground is level and closed.
        ++started;
        check(!claim->earthworks_pending, "the earthworks are done before the structure starts");
        const Terrain& terrain = test_access(steps.simulation).terrain();
        const auto span = terrain.sample_span(claim->x, claim->y, claim->half_x, claim->half_y);
        for (int row = span.first_y; row <= span.last_y; ++row) {
            for (int column = span.first_x; column <= span.last_x; ++column) {
                check(terrain.data()[static_cast<std::size_t>(row) * Terrain::GRID_SIZE + static_cast<std::size_t>(column)] == claim->pad_height,
                      "every height sample under the pad is the pad height");
            }
        }
        check(!steps.walkable_at(claim->x, claim->y), "and the ground is closed");
    }
    check(started == sites.size(), "every structure started");
    check(walkable_while_levelling, "the ground stays open while it is being levelled");
}

TEST(a_site_refused_before_the_grid_is_still_refused_and_each_colour_means_the_same) {
    Ground steps(true);
    const auto flat = steps.snap(-12000.0f, 0.0f);
    const auto slope = steps.snap(-2000.0f, 0.0f);
    const auto cliff = steps.snap(1000.0f, 0.0f);
    const StructureSite build = steps.simulation.assess_structure_site(kOutpost, flat.x, flat.y);
    const StructureSite level = steps.simulation.assess_structure_site(kOutpost, slope.x, slope.y);
    const StructureSite refuse = steps.simulation.assess_structure_site(kOutpost, cliff.x, cliff.y);
    check(build.buildable && !build.earthworks, "flat ground builds as it stands (orange)");
    check(level.buildable && level.earthworks, "a 0.55 slope gets earthworks first (yellow)");
    check(!refuse.buildable, "a 1.0 slope is refused (red)");
    check(!steps.queue(cliff), "and cannot be queued");
    const EntityId engineer = static_cast<EntityId>(
        test_access(steps.simulation).create_unit_with_type(fx(-12000.0f), fx(500.0f), UnitType::INDUSTRIAL_ENGINEERING, kSide));
    check(!steps.simulation.resolve_structure_site(engineer, kOutpost, cliff.x, cliff.y, Fixed::zero()).has_value(), "nor resolved");
    check(steps.simulation.engineer_build_refusal(engineer, kSide, 100 + kOutpost, cliff.x, cliff.y) == "SITE NOT BUILDABLE", "and says so");
}

// ---- Determinism and state ---------------------------------------------------------------------------

TEST(the_same_orders_on_the_grid_give_the_same_match_every_time) {
    const auto play = [] {
        Ground steps(true);
        std::vector<std::uint64_t> hashes;
        const EntityId engineer = static_cast<EntityId>(
            test_access(steps.simulation).create_unit_with_type(fx(-8000.0f), fx(0.0f), UnitType::INDUSTRIAL_ENGINEERING, kSide));
        for (int tick = 0; tick < 1600; ++tick) {
            if (tick == 1) steps.simulation.issue_engineer_build_command(engineer, kSide, 100 + kOutpost, fx(-7400.0f), fx(0.0f));
            if (tick == 2) steps.simulation.issue_engineer_build_command(engineer, kSide, 100 + kOutpost, fx(-7650.0f), fx(0.0f), true);
            if (tick == 3) steps.simulation.issue_faction_structure_command(kSide, kOutpost, fx(-12000.37f), fx(-500.61f));
            if (tick == 4) steps.simulation.issue_faction_structure_command(kSide, kOutpost, fx(-11937.5f), fx(-500.0f));
            steps.simulation.step();
            hashes.push_back(steps.simulation.full_state_hash());
        }
        return hashes;
    };
    const auto first = play(), second = play();
    check(first == second, "tick for tick the same state");
    check(first[10] != first[1500], "and the match did something");
}

TEST(a_save_with_earthworks_still_to_be_done_loads_and_goes_on_the_same_way) {
    Ground steps(true);
    const auto p = steps.snap(-2000.0f, 0.0f);
    check(steps.queue(p), "a site needing earthworks");
    for (int tick = 0; tick < 50; ++tick) steps.simulation.step();
    check(steps.claim_at(p.x, p.y)->earthworks_pending, "saved while its earthworks are under way");
    const auto save = save_to_bytes(steps.simulation);
    Simulation loaded;
    const std::string problem = load_from_bytes(loaded, save);
    check(problem.empty(), problem);
    check(loaded.full_state_hash() == steps.simulation.full_state_hash(), "the same state");
    const SiteClaim& claim = test_access(loaded).sites().claims.back();
    check(claim.earthworks_pending && claim.x == p.x && claim.half_x == p.half_x, "the claim and its flag come back");
    for (int tick = 0; tick < 20 * 60; ++tick) {
        steps.simulation.step();
        loaded.step();
        check(loaded.full_state_hash() == steps.simulation.full_state_hash(), "tick for tick the same");
    }
    check(!test_access(loaded).sites().claims.back().earthworks_pending, "and the earthworks finish in both");
}

TEST(a_claims_earthworks_flag_is_part_of_the_full_state_hash) {
    Ground steps(true);
    const auto p = steps.snap(-2000.0f, 0.0f);
    check(steps.queue(p), "a site needing earthworks");
    SiteClaim& claim = test_access(steps.simulation).sites().claims.back();
    const std::uint64_t pending = steps.simulation.full_state_hash();
    claim.earthworks_pending = false;
    const std::uint64_t done = steps.simulation.full_state_hash();
    claim.earthworks_pending = true;
    check(pending != done, "the flag changes the hash");
    check(steps.simulation.full_state_hash() == pending, "and only the flag");
}
