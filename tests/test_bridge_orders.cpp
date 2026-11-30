// The engine's orders that name a place (src/bridge/orders.hpp). A number that is none must refuse
// the whole order: taken into Fixed, "not a number" would be 0, an order to the middle of the map.
// So every order here is one the middle of the map would take, and is checked to be taken there.

#include <cstddef>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "bridge/debug_access.hpp"
#include "bridge/orders.hpp"
#include "test_framework.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {

void check(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error(what);
}

// NaN, both infinities, and a double too large for single precision's range or for Fixed.
const double kNoNumbers[] = {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
                             -std::numeric_limits<double>::infinity(), 1.0e38, -1.0e38, 2.0e14};

// `give` takes the order's figures and says whether anything was queued. It is taken with `good`
// ones, and with any one of them (or all of them) no number it queues nothing.
void refuses_what_is_no_number(Simulation& simulation, const std::string& order, const std::vector<double>& good,
                               const std::function<bool(const std::vector<double>&)>& give) {
    test_access(simulation).command_manager().clear_local_commands();
    check(give(good) && test_access(simulation).command_manager().local_command_count() > 0, order + " is taken at the middle of the map");
    test_access(simulation).command_manager().clear_local_commands();
    for (const double bad : kNoNumbers) {
        for (std::size_t which = 0; which <= good.size(); ++which) {
            std::vector<double> figures = good;
            if (which < good.size()) figures[which] = bad;
            else figures.assign(good.size(), bad);
            check(!give(figures) && test_access(simulation).command_manager().local_command_count() == 0,
                  order + " with figure " + std::to_string(which) + " = " + std::to_string(bad));
        }
    }
}

constexpr FactionId kBuilder = FactionId::INDUSTRIAL_EXPERIMENTAL;

}  // namespace

TEST(an_order_to_a_place_that_is_no_number_queues_nothing) {
    Simulation simulation;
    test_access(simulation).configure_world_size(Fixed::from_int(40000), Fixed::from_int(40000));
    simulation.start();
    test_access(simulation).enable_ai(false);
    const EntityId post = test_access(simulation).create_faction_base(kBuilder, Fixed::from_int(-2000), Fixed::zero());
    const auto engineer = static_cast<EntityId>(test_access(simulation).create_unit_with_type(
        Fixed::from_int(-1900), Fixed::zero(), UnitType::INDUSTRIAL_ENGINEERING, kBuilder));
    const auto tank = static_cast<EntityId>(
        test_access(simulation).create_unit_with_type(Fixed::zero(), Fixed::zero(), UnitType::INDUSTRIAL_MBT, kBuilder));
    check(post != INVALID_ENTITY && engineer != INVALID_ENTITY && tank != INVALID_ENTITY, "a post and two units");
    test_access(simulation).set_reinforcement_resources(kBuilder, Amount::from_int(100000), Amount::from_int(100000));
    assign_capability(test_access(simulation).component_manager(), tank, SeizureCapability::CONSTRUCT_FOB);
    test_access(simulation).production_manager().add_resource_node(
        900, ResourceNode{Fixed::zero(), Fixed::zero(), Amount::from_int(10), Amount::from_int(10), ResourceNode::Type::METAL, false});
    const std::vector<EntityId> units{tank};

    refuses_what_is_no_number(simulation, "a move", {0.0, 0.0, 3.0}, [&](const std::vector<double>& a) {
        return bridge::issue_move(simulation, units, kBuilder, a[0], a[1], a[2], false) != 0;
    });
    refuses_what_is_no_number(simulation, "a build", {0.0, 0.0}, [&](const std::vector<double>& a) {
        return bridge::issue_build(simulation, {post}, kBuilder, a[0], a[1],
                                   static_cast<std::int64_t>(UnitType::INDUSTRIAL_ENGINEERING)) != 0;
    });
    refuses_what_is_no_number(simulation, "a harvest order", {0.0, 0.0}, [&](const std::vector<double>& a) {
        return bridge::issue_harvest(simulation, units, kBuilder, a[0], a[1]) != 0;
    });
    refuses_what_is_no_number(simulation, "a forward base", {0.0, 0.0}, [&](const std::vector<double>& a) {
        return bridge::issue_install(simulation, units, kBuilder, a[0], a[1], InstallationType::FORWARD_OPERATING_BASE) != 0;
    });
    refuses_what_is_no_number(simulation, "a structure", {0.0, 0.0}, [&](const std::vector<double>& a) {
        return bridge::queue_structure(simulation, kBuilder, 0, a[0], a[1]);
    });
    refuses_what_is_no_number(simulation, "a unit order", {0.0, 0.0}, [&](const std::vector<double>& a) {
        return bridge::queue_unit(simulation, kBuilder, UnitType::INDUSTRIAL_ENGINEERING, a[0], a[1]);
    });
    refuses_what_is_no_number(simulation, "an engineer's build", {0.0, 0.0}, [&](const std::vector<double>& a) {
        return bridge::engineer_build(simulation, engineer, kBuilder, 100, a[0], a[1], false);
    });
    refuses_what_is_no_number(simulation, "a road", {0.0, 0.0, 500.0, 0.0}, [&](const std::vector<double>& a) {
        return bridge::queue_road(simulation, engineer, kBuilder, a[0], a[1], a[2], a[3]);
    });
    refuses_what_is_no_number(simulation, "destroying a site", {0.0, 0.0}, [&](const std::vector<double>& a) {
        return bridge::destroy_site(simulation, tank, kBuilder, a[0], a[1]);
    });
    simulation.step();
    check(test_access(simulation).production_manager().resource_nodes().count(900) == 1, "the site stands");
}

TEST(a_reinforcement_zone_or_a_paradrop_at_no_place_is_refused_with_a_reason) {
    constexpr FactionId side = FactionId::ELITE_PRECISION;
    constexpr UnitType scout_car = static_cast<UnitType>(13);   // the Pathfinder Scout Car, dropped by parachute
    {
        Simulation simulation;
        test_access(simulation).configure_world_size(Fixed::from_int(40000), Fixed::from_int(40000));
        simulation.start();
        test_access(simulation).enable_ai(false);
        check(test_access(simulation).create_faction_base(side, Fixed::from_int(-100), Fixed::zero()) != INVALID_ENTITY, "a post");
        test_access(simulation).territorial_control_manager().add_installation(Fixed::zero(), Fixed::zero(), InstallationType::AIRFIELD, side);
        test_access(simulation).territorial_control_manager().add_installation(Fixed::from_int(-4000), Fixed::zero(), InstallationType::AIRFIELD, side);
        check(test_access(simulation).configure_reinforcement_delivery(Fixed::zero(), Fixed::zero(), Fixed::from_int(20), side), "delivery");
        check(bridge::reinforcement_zone_refusal(simulation, side, 0.0, 0.0).empty(), "the middle of the map would be taken");
        for (const double bad : kNoNumbers) {
            check(bridge::reinforcement_zone_refusal(simulation, side, bad, 0.0) == "SELECT A FRIENDLY AIRFIELD" &&
                      bridge::reinforcement_zone_refusal(simulation, side, 0.0, bad) == "SELECT A FRIENDLY AIRFIELD",
                  "the reason given");
        }
        refuses_what_is_no_number(simulation, "a reinforcement zone", {0.0, 0.0}, [&](const std::vector<double>& a) {
            return bridge::select_reinforcement_zone(simulation, side, a[0], a[1]);
        });
    }
    Simulation simulation;
    test_access(simulation).configure_world_size(Fixed::from_int(40000), Fixed::from_int(40000));
    simulation.start();
    test_access(simulation).enable_ai(false);
    const EntityId post = test_access(simulation).create_faction_base(side, Fixed::from_int(-3000), Fixed::zero());
    const EntityId enemy = test_access(simulation).create_faction_base(FactionId::MASS_WARFARE, Fixed::from_int(9000), Fixed::zero());
    test_access(simulation).set_forces_by_transport(true);
    test_access(simulation).set_reinforcement_resources(side, Amount::from_int(5000), Amount::from_int(3000));
    const int spotter = test_access(simulation).create_unit_with_type(Fixed::from_int(-100), Fixed::zero(), scout_car, side);
    check(post != INVALID_ENTITY && enemy != INVALID_ENTITY && spotter > 0, "two posts and a spotter");
    test_access(simulation).begin_match(post, enemy);
    for (int tick = 0; tick < 10; ++tick) simulation.step();
    check(bridge::paradrop_refusal(simulation, side, scout_car, 0.0, 0.0, 1).empty(),
          "a drop on the middle of the map would fly: " + bridge::paradrop_refusal(simulation, side, scout_car, 0.0, 0.0, 1));
    for (const double bad : kNoNumbers) {
        check(bridge::paradrop_refusal(simulation, side, scout_car, bad, 0.0, 1) == "NO DROP ZONE THERE" &&
                  bridge::paradrop_refusal(simulation, side, scout_car, 0.0, bad, 1) == "NO DROP ZONE THERE",
              "the reason given");
    }
    refuses_what_is_no_number(simulation, "a paradrop", {0.0, 0.0}, [&](const std::vector<double>& a) {
        return bridge::issue_paradrop(simulation, side, scout_car, a[0], a[1], 1) != 0;
    });
}

// The calls that change the world at once, which only the engine's test scripts make.
TEST(a_spawn_or_a_direct_move_at_no_place_does_nothing) {
    Simulation simulation;
    simulation.start();
    test_access(simulation).enable_ai(false);
    const auto tank = static_cast<EntityId>(
        test_access(simulation).create_unit_with_type(Fixed::from_int(20), Fixed::zero(), UnitType::INDUSTRIAL_MBT, kBuilder));
    check(tank != INVALID_ENTITY, "a tank");
    const std::size_t before = simulation.entity_count();
    for (const double bad : kNoNumbers) {
        check(bridge::create_unit(rts::bridge::debug_world(simulation), bad, 0.0) == Entity{}.id && bridge::create_unit(rts::bridge::debug_world(simulation), 0.0, bad) == Entity{}.id,
              "no unit");
        check(bridge::create_faction_base(rts::bridge::debug_world(simulation), kBuilder, bad, 0.0) == INVALID_ENTITY &&
                  bridge::create_faction_base(rts::bridge::debug_world(simulation), kBuilder, 0.0, bad) == INVALID_ENTITY,
              "no base");
        check(bridge::create_unit_with_type(rts::bridge::debug_world(simulation), bad, 0.0, UnitType::INDUSTRIAL_MBT, kBuilder) == -1 &&
                  bridge::create_unit_with_type(rts::bridge::debug_world(simulation), 0.0, bad, UnitType::INDUSTRIAL_MBT, kBuilder) == -1,
              "no unit of a type");
        bridge::move_formation(rts::bridge::debug_world(simulation), {tank}, bad, 0.0, 3.0);
        bridge::move_formation(rts::bridge::debug_world(simulation), {tank}, 0.0, bad, 3.0);
        bridge::move_formation(rts::bridge::debug_world(simulation), {tank}, 0.0, 0.0, bad);
        check(!simulation.has_move_target(tank), "no move");
    }
    check(simulation.entity_count() == before, "nothing was made");
    check(bridge::create_unit_with_type(rts::bridge::debug_world(simulation), 0.0, 0.0, UnitType::INDUSTRIAL_MBT, kBuilder) > 0,
          "the middle of the map takes a unit");
    bridge::move_formation(rts::bridge::debug_world(simulation), {tank}, 0.0, 0.0, 3.0);
    check(simulation.has_move_target(tank), "and a move");
}
