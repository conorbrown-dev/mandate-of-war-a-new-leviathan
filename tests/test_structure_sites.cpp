// Structure sites and the construction that follows: what the ground costs to level, where an
// engineer stands, and who has to move when a building goes up.

#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "map/heightfield_file.hpp"
#include "simulation/simulation.hpp"
#include "engineer_builds.hpp"
#include "bridge/orders.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {

void verify(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

constexpr FactionId kSide = FactionId::ELITE_PRECISION;

void fill(Simulation& simulation, EntityId post) {
    auto& store = test_access(simulation).production_manager().storages().at(post).tactical;
    store.materials = {Amount::from_int(100000), Amount::from_int(100000), Amount::zero()};
    store.fuel = {Amount::from_int(100000), Amount::from_int(100000)};
}

// A 319 m world with one height sample to the metre, rising half a metre for each metre east, so
// that every sampled height is exact.
struct HalfSlope {
    Simulation simulation;
    EntityId post = INVALID_ENTITY;
    HalfSlope() {
        std::vector<float> data(320 * 320, 0.0f);
        for (int row = 0; row < 320; ++row) {
            for (int column = 0; column < 320; ++column) data[row * 320 + column] = 0.5f * static_cast<float>(column);
        }
        const std::string path = temp_file("half_slope_terrain.json");
        write_heightfield(path, 320, 320, data);
        simulation.start();
        test_access(simulation).enable_ai(false);
        test_access(simulation).configure_world_size(fx(319.0f), fx(319.0f));
        post = test_access(simulation).create_faction_base(kSide, fx(-120.0f), fx(-120.0f));
        test_access(simulation).terrain().load_from_file(path);
        fill(simulation, post);
    }
};

}  // namespace

TEST(earthworks_are_priced_and_timed_exactly_from_the_ground) {
    HalfSlope ground;
    // Under a 60 m footprint the samples stand 15, 7.5, 0, 7.5 and 15 m off their mean: 9 m on average.
    const StructureSite site = ground.simulation.assess_structure_site(0, Fixed::zero(), Fixed::zero());
    verify(site.buildable && site.earthworks, "ground rising 0.5 needs earthworks");
    verify(site.pad_height == Fixed::from_ratio(319, 4), "the pad is the mean height, 79.75 m");
    verify(site.material == Amount::from_int(40 + 9 * 6), "94 Materials");
    verify(site.fuel == Amount::from_int(30 + 9 * 4), "66 fuel");
    verify(site.seconds == legacy::Single::from_int(6 + 9 * 2), "24 seconds");
}

TEST(finished_earthworks_find_their_snapped_site) {
    HalfSlope ground;
    auto& simulation = ground.simulation;
    // A place off the grid: the order is snapped as it enters, the job keeps the snapped place, and the
    // finished job finds its own claim there. (On this 319 m map a build cell is a quarter metre.)
    const Fixed x = Fixed::from_raw(7 * Fixed::kOneRaw + 12345), y = Fixed::from_raw(-3 * Fixed::kOneRaw - 54321);
    const construction::GridFootprint site = simulation.snap_structure_site(0, x, y);
    verify(site.cells_x == 240 && site.cells_y == 240 && site.half_x == Fixed::from_int(30), "60 m is 240 quarter-metre cells");
    verify(site.x != x && site.y != y, "the place is off the grid");
    verify(test_access(simulation).queue_structure(ground.post, kSide, 0, x, y), "the outpost is queued");
    const auto& queue = test_access(simulation).production_manager().production_lines().at(ground.post).queue;
    verify(queue.size() == 2 && queue.front().target_x == site.x && queue.front().target_y == site.y, "the job keeps the snapped place");
    verify(test_access(simulation).sites().claims.back().earthworks_pending, "the claim waits for its earthworks");
    const std::uint32_t revision = test_access(simulation).terrain().revision();
    for (int tick = 0; tick < 20 * 30; ++tick) simulation.step();
    verify(test_access(simulation).terrain().revision() == revision + 1, "the ground is levelled");
    verify(!test_access(simulation).sites().claims.back().earthworks_pending, "and the claim no longer waits");
    verify(test_access(simulation).terrain().height_at(site.x - Fixed::from_int(20), site.y) ==
               test_access(simulation).terrain().height_at(site.x + Fixed::from_int(20), site.y),
           "and is level across the pad");
}

TEST(a_structure_order_at_no_place_is_refused_not_moved_to_the_middle_of_the_map) {
    Simulation simulation;
    simulation.start();
    test_access(simulation).enable_ai(false);
    test_access(simulation).configure_world_size(fx(40000.0f), fx(40000.0f));
    const EntityId post = test_access(simulation).create_faction_base(kSide, fx(-12000.0f), fx(0.0f));
    fill(simulation, post);
    verify(simulation.validate_structure_placement(0, Fixed::zero(), Fixed::zero()), "the middle of the map would take it");
    const double none = std::numeric_limits<double>::quiet_NaN();
    const double endless = std::numeric_limits<double>::infinity();
    for (const double bad : {none, endless, -endless}) {
        verify(!bridge::queue_structure(simulation, kSide, 0, bad, 0.0), "no order for a bad x");
        verify(!bridge::queue_structure(simulation, kSide, 0, 0.0, bad), "no order for a bad y");
    }
    simulation.step();
    verify(test_access(simulation).production_manager().production_lines().at(post).queue.empty(), "nothing is queued");
}

TEST(an_engineer_stands_ten_metres_beyond_the_clearance_on_the_side_it_comes_from) {
    Simulation simulation;
    simulation.start();
    test_access(simulation).enable_ai(false);
    test_access(simulation).configure_world_size(fx(40000.0f), fx(40000.0f));   // 125 m navigation cells
    const EntityId post = test_access(simulation).create_faction_base(kSide, fx(-17500.0f), fx(-1500.0f));
    fill(simulation, post);
    const auto engineer = static_cast<EntityId>(
        test_access(simulation).create_unit_with_type(fx(-17000.0f), fx(-3000.0f), UnitType::INDUSTRIAL_ENGINEERING, kSide));
    const auto approach_to = [&](std::uint16_t build, float x, float y) {
        verify(simulation.issue_engineer_build_command(engineer, kSide, build, fx(x), fx(y)) == 1, "the build is ordered");
        simulation.step();
        const auto& builds = waiting_of(simulation, engineer);
        verify(!builds.empty() && builds.front().started, "the engineer sets off");
        return builds.front().approach;
    };
    // From due west: an airfield clears 125 m and one and a half cells, 312.5 m, that way.
    const Position west = approach_to(102, -15000.0f, -3000.0f);
    verify(west.x == fx(-15322.5f) && west.y == fx(-3000.0f), "322.5 m short, due west");
    // From the south-west at 45 degrees to a unit's site: 7 m back along the diagonal.
    const float at_x = std::round(fl(simulation.get_unit_x(engineer))), at_y = std::round(fl(simulation.get_unit_y(engineer)));
    const float from_x = fl(simulation.get_unit_x(engineer)), from_y = fl(simulation.get_unit_y(engineer));
    const float target_x = at_x + 1000.0f, target_y = at_y + 1000.0f;
    const Position diagonal = approach_to(0, target_x, target_y);
    const float length = std::hypot(target_x - from_x, target_y - from_y);
    verify(std::abs(fl(diagonal.x) - (target_x - 7.0f * (target_x - from_x) / length)) < 0.01f &&
           std::abs(fl(diagonal.y) - (target_y - 7.0f * (target_y - from_y) / length)) < 0.01f, "7 m back along the diagonal");
}

TEST(a_unit_caught_inside_a_finished_building_leaves_by_the_nearest_side_the_first_on_a_tie) {
    Simulation simulation;
    simulation.start();
    test_access(simulation).enable_ai(false);
    test_access(simulation).configure_world_size(fx(40000.0f), fx(40000.0f));
    const EntityId post = test_access(simulation).create_faction_base(kSide, fx(-12000.0f), fx(0.0f));
    fill(simulation, post);
    verify(test_access(simulation).queue_structure(post, kSide, 0, Fixed::from_int(1000), Fixed::zero()), "an outpost is queued");
    // At the centre every side is equally near: the unit goes east, the side listed first, one
    // footprint half (two 31.25 m build cells, so 31.25 m) and two 125 m cells out. It is moved
    // when the outpost's construction starts.
    const int caught = test_access(simulation).create_unit_with_type(fx(1000.0f), fx(0.0f), UnitType::ELITE_MAIN_BATTLE_TANK, kSide);
    verify(caught > 0, "a tank stands on the site");
    for (int tick = 0; tick < 400; ++tick) simulation.step();
    verify(fl(simulation.get_unit_x(static_cast<EntityId>(caught))) == 1281.25f &&
           fl(simulation.get_unit_y(static_cast<EntityId>(caught))) == 0.0f, "it comes out east");
}
