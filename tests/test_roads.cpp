// Roads and driving off them: what a stretch of ground wears off a vehicle, where a road may run,
// and what a road order at no place does.

#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "map/heightfield_file.hpp"
#include "ecs/components/off_road.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/off_road.hpp"
#include "simulation/simulation.hpp"
#include "bridge/orders.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {

void verify(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

}  // namespace

TEST(a_stretch_driven_wears_by_the_exact_product_rounded_once_to_a_millionth) {
    const Fixed rate = Fixed::from_raw(1311);      // 0.02 a metre, as the settings hold it
    const Fixed on_road = Fixed::from_raw(5243);   // 0.08
    const Fixed march = Fixed::from_raw(40960);    // 0.625, five eighths
    const Fixed tank = Fixed::from_raw(52429);     // 0.8
    const Fixed one = Fixed::one();
    verify(off_road_cost(Fixed::from_int(1000), rate, one, one, one) == Amount::from_raw(20004272), "1 km: 20.004272");
    verify(off_road_cost(Fixed::from_int(1000), rate, on_road, march, tank) == Amount::from_raw(800192),
           "the same on a road, marching, in a tank: 0.800192");
    verify(off_road_cost(Fixed::from_ratio(1, 2), rate, one, one, tank) == Amount::from_raw(8002), "half a metre: 0.008002");
    verify(off_road_cost(Fixed::zero(), rate, one, one, one) == Amount::zero() &&
           off_road_cost(Fixed::from_int(-5), rate, one, one, one) == Amount::zero(), "nothing driven, nothing worn");
    verify(off_road_cost(Fixed::max(), Fixed::max(), one, one, one) == Amount::max(), "and an absurd figure saturates");
}

TEST(wear_keeps_adding_up_however_much_has_built_up) {
    Simulation simulation;
    simulation.start();
    test_access(simulation).enable_ai(false);
    const auto id = static_cast<EntityId>(
        test_access(simulation).create_unit_with_type(fx(0.0f), fx(0.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
    auto* wear = test_access(simulation).component_manager().get_component<OffRoadWear>(id);
    verify(wear != nullptr, "a tank wears");
    // A floating-point total this large steps by 1/32: a tick's few thousandths would be lost.
    wear->accumulated = Amount::from_int(300000);
    verify(simulation.issue_commands({id}, FactionId::ELITE_PRECISION, CommandType::MOVE, fx(100.0f), fx(0.0f)) == 1, "it sets off");
    const auto& settings = get_off_road_settings();
    Amount expected = Amount::from_int(300000);
    int ticks_driven = 0;
    for (int tick = 0; tick < 100; ++tick) {
        const float from_x = fl(simulation.get_unit_x(id)), from_y = fl(simulation.get_unit_y(id));
        simulation.step();
        const Fixed driven = motion::length(fx(fl(simulation.get_unit_x(id))) - fx(from_x),
                                            fx(fl(simulation.get_unit_y(id))) - fx(from_y));
        const Amount step = off_road_cost(driven, settings.wear_per_meter, Fixed::one(), Fixed::one(),
                                          off_road_unit_factor(UnitType::ELITE_MAIN_BATTLE_TANK));
        expected += step;
        ticks_driven += step > Amount::zero() ? 1 : 0;
        verify(test_access(simulation).component_manager().get_component<OffRoadWear>(id)->accumulated == expected,
               "every tick's wear is in the total, at tick " + std::to_string(tick));
    }
    verify(ticks_driven > 20, "it did drive");
}

TEST(a_road_order_at_no_place_builds_nothing_rather_than_a_road_to_the_middle_of_the_map) {
    Simulation simulation;
    simulation.start();
    test_access(simulation).configure_world_size(fx(40000.0f), fx(40000.0f));
    test_access(simulation).enable_ai(false);
    const auto side = FactionId::INDUSTRIAL_EXPERIMENTAL;
    verify(test_access(simulation).create_faction_base(side, fx(-17500.0f), fx(-1500.0f)) != INVALID_ENTITY, "a post");
    const auto engineer = static_cast<EntityId>(
        test_access(simulation).create_unit_with_type(fx(-17500.0f), fx(-1500.0f), UnitType::INDUSTRIAL_ENGINEERING, side));
    const float good[4] = {0.0f, 0.0f, 500.0f, 0.0f};
    verify(simulation.road_order_refusal(engineer, side, fx(good[0]), fx(good[1]), fx(good[2]), fx(good[3])).empty(),
           "a road from the middle of the map would be taken");
    const double none = std::numeric_limits<double>::quiet_NaN();
    const double endless = std::numeric_limits<double>::infinity();
    for (const double bad : {none, endless, -endless}) {
        for (int which = 0; which < 4; ++which) {
            double at[4] = {good[0], good[1], good[2], good[3]};
            at[which] = bad;
            verify(!bridge::queue_road(simulation, engineer, side, at[0], at[1], at[2], at[3]), "refused");
        }
    }
    simulation.step();
    verify(simulation.road_network().segments().empty(), "nothing is under construction");
}

TEST(a_road_may_climb_as_steeply_as_one_in_one_and_no_more) {
    // A 319 m world with one height sample to the metre, so every sampled height is exact.
    const auto ramp = [](const char* name, float rise_per_metre) {
        std::vector<float> data(320 * 320, 0.0f);
        for (int row = 0; row < 320; ++row) {
            for (int column = 0; column < 320; ++column) data[row * 320 + column] = rise_per_metre * static_cast<float>(column);
        }
        const std::string path = temp_file(name);
        write_heightfield(path, 320, 320, data);
        return path;
    };
    for (const auto& [rise, allowed] : {std::pair<float, bool>{1.0f, true}, std::pair<float, bool>{1.015625f, false}}) {
        Simulation simulation;
        simulation.start();
        test_access(simulation).configure_world_size(fx(319.0f), fx(319.0f));
        test_access(simulation).terrain().load_from_file(ramp("road_ramp_terrain.json", rise));
        verify(simulation.validate_road_placement(Fixed::from_int(-50), Fixed::zero(), Fixed::from_int(50), Fixed::zero()) == allowed,
               allowed ? "one in one is allowed" : "steeper is not");
    }
}
