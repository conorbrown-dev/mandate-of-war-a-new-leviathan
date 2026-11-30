// What the bridge does with the engine's plain numbers (src/bridge/arguments.hpp): which orders
// reach the simulation at all, and whose orders a player may be shown.

#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

#include "bridge/debug_access.hpp"
#include "bridge/arguments.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;
using namespace rts::bridge;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }
}  // namespace

TEST(only_0_to_2_name_a_side) {
    check(faction_of(0) == FactionId::ELITE_PRECISION && faction_of(1) == FactionId::MASS_WARFARE &&
              faction_of(2) == FactionId::INDUSTRIAL_EXPERIMENTAL,
          "the three sides");
    check(!faction_of(-1) && !faction_of(3) && !faction_of(257) && !faction_of(std::int64_t{1} << 32),
          "no other number is a side, and none wraps into one");
}

TEST(an_order_takes_all_its_units_or_none) {
    const std::vector<std::int32_t> good{3, 1};
    const auto ids = order_ids(good);
    check(ids && *ids == std::vector<EntityId>({3, 1}), "positive ids pass, in the order given");
    check(!order_ids({}), "no units is no order");
    check(!order_ids(std::vector<std::int32_t>{3, 0}), "an id of 0 refuses the whole order");
    check(!order_ids(std::vector<std::int32_t>{-1, 3}), "so does a negative id");
    check(order_ids(std::vector<std::int32_t>(MAX_COMMANDS_PER_TICK, 1)).has_value(), "a full tick of commands passes");
    check(!order_ids(std::vector<std::int32_t>(MAX_COMMANDS_PER_TICK + 1, 1)), "one more does not");
}

TEST(a_formation_move_skips_negative_ids) {
    const auto ids = formation_ids(std::vector<std::int32_t>{-4, 0, 5});
    check(ids && *ids == std::vector<EntityId>({0, 5}), "negative ids are dropped, 0 is kept");
    const auto none = formation_ids(std::vector<std::int32_t>{-4});
    check(none && none->empty(), "only negative ids leaves an empty move");
    check(!formation_ids({}), "no ids at all is no move");
    check(formation_ids(std::vector<std::int32_t>(static_cast<size_t>(kMaxBatchEntities), 1)).has_value(), "the limit passes");
    check(!formation_ids(std::vector<std::int32_t>(static_cast<size_t>(kMaxBatchEntities) + 1, 1)), "past it nothing moves");
}

TEST(an_attack_target_is_a_positive_32_bit_id) {
    constexpr std::int64_t last = std::numeric_limits<std::uint32_t>::max();
    check(target_id(1) == EntityId{1} && target_id(last) == static_cast<EntityId>(last), "the whole range of ids");
    check(!target_id(0) && !target_id(-1) && !target_id(last + 1), "nothing outside it, and nothing wraps");
}

TEST(a_player_sees_the_route_and_waypoints_of_its_own_units_only) {
    Simulation simulation;
    simulation.start();
    test_access(simulation).enable_ai(false);
    const auto unit = static_cast<std::int32_t>(test_access(simulation).create_unit_with_type(
        fx(-40.0f), fx(0.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
    check(unit > 0, "the unit exists");
    check(visible_route(simulation, unit, 0, 128).empty() && visible_waypoints(simulation, unit, 0, 32).empty(),
          "a unit with no order has neither");
    test_access(simulation).move_units_formation({static_cast<EntityId>(unit)}, fx(40.0f), fx(0.0f), fx(5.0f));
    test_access(simulation).move_units_formation({static_cast<EntityId>(unit)}, fx(40.0f), fx(40.0f), fx(5.0f), true);

    Points whole;
    check(simulation.get_unit_route(static_cast<EntityId>(unit), whole) && whole.size() >= 2, "the unit has a route");
    check(visible_route(simulation, unit, 0, 128) == whole, "its side is shown the whole route");
    check(visible_route(simulation, unit, 0, 1) == Points{whole.front()}, "cut to the room asked for");
    const auto waypoints = simulation.get_unit_waypoints(static_cast<EntityId>(unit));
    check(waypoints.size() == 2, "a destination and one queued waypoint");
    check(visible_waypoints(simulation, unit, 0, 32) == waypoints, "its side is shown both");
    check(visible_waypoints(simulation, unit, 0, 1) == Points{waypoints.front()}, "cut to the room asked for");

    for (const int player : {1, 2, 3, -1, 256}) {
        check(visible_route(simulation, unit, player, 128).empty() && visible_waypoints(simulation, unit, player, 32).empty(),
              "another side, or a number that names none, is shown nothing");
    }
    for (const std::int32_t id : {0, -1, unit + 1000}) {
        check(visible_route(simulation, id, 0, 128).empty() && visible_waypoints(simulation, id, 0, 32).empty(),
              "a bad or unknown id shows nothing");
    }
    check(!simulation.may_see_orders(FactionId::ELITE_PRECISION, static_cast<EntityId>(unit + 1000)),
          "an unknown entity is nobody's");
}

// The theatre calls take the engine's doubles. A number that is none changes nothing: turned into
// Fixed, "not a number" would be a zero, which is a size, a place and a reach.
TEST(the_theatre_calls_refuse_numbers_that_are_none) {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double endless = std::numeric_limits<double>::infinity();
    {
        Simulation simulation;
        for (const double bad : {nan, endless, -endless, 1.0e300, 0.999, 0.0, -40000.0}) {
            check(!configure_world_size(rts::bridge::debug_world(simulation), bad, 40000.0) && !configure_world_size(rts::bridge::debug_world(simulation), 40000.0, bad), "no size");
        }
        check(test_access(simulation).pathfinding().cell_extent() == Fixed::one(), "the theatre is as it was");
        check(configure_world_size(rts::bridge::debug_world(simulation), 40000.0, 40000.0) && test_access(simulation).pathfinding().cell_extent() == Fixed::from_int(125),
              "a size is taken");
    }
    Simulation simulation;
    check(is_land_position(simulation, 0.0, 0.0), "land, with no water rules");
    for (const double bad : {nan, endless, -endless, 1.0e300}) {
        check(!is_land_position(simulation, bad, 0.0) && !is_land_position(simulation, 0.0, bad), "not a place");
    }
    const auto open_cells = [&simulation] {
        int open = 0;
        for (int y = 0; y < 320; ++y) {
            for (int x = 0; x < 320; ++x) open += test_access(simulation).pathfinding().is_walkable(x, y) ? 1 : 0;
        }
        return open;
    };
    const int all = 320 * 320;
    for (const double bad : {nan, endless, -endless, 1.0e300}) {
        check(!block_civilian_area(rts::bridge::debug_world(simulation), bad, 0.5, 2.0) && !block_civilian_area(rts::bridge::debug_world(simulation), 0.5, bad, 2.0) &&
                  !block_civilian_area(rts::bridge::debug_world(simulation), 0.5, 0.5, bad),
              "refused");
    }
    // A radius a hair below nothing, which rounding up would make nothing.
    check(!block_civilian_area(rts::bridge::debug_world(simulation), 0.5, 0.5, -1.0e-9) && !block_civilian_area(rts::bridge::debug_world(simulation), 0.5, 0.5, -1.0),
          "a negative radius is refused");
    check(open_cells() == all, "none of them closed a cell");
    check(block_civilian_area(rts::bridge::debug_world(simulation), 0.5, 0.5, 0.0) && open_cells() == all - 1, "a radius of nothing closes the one cell");
}
