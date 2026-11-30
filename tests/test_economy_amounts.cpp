// Resource amounts in whole millionths (S24a). The old floating-point stores had two faults, and
// the first two scenarios fail on them: what a vehicle paid for fuel depended on how full the store
// was (21.76 or 20.82 for the same drive), and a structure paid for as it was built did not cost
// its price (this airfield cost 600.46 of 600).

#include <cstdint>
#include <stdexcept>

#include "shells.hpp"
#include "support/combat_rig.hpp"
#include "ecs/component_manager.hpp"
#include "ecs/components/faction.hpp"
#include "logistics/logistics.hpp"
#include "simulation/number_types.hpp"
#include "simulation/simulation.hpp"
#include "spatial/spatial_grid.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"
#include "support/logistics_rig.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

struct Drive {
    Amount taken;
    float x = 0.0f;
};

// One engineering vehicle drives for ten minutes with this much fuel in its side's store.
Drive drive_with(int fuel_in_store) {
    Simulation s;
    test_access(s).configure_world_size(fx(40000.0f), fx(40000.0f));
    s.start();
    test_access(s).enable_ai(false);
    test_access(s).set_ground_fuel_burn(true);
    const auto side = FactionId::INDUSTRIAL_EXPERIMENTAL;
    const EntityId post = test_access(s).create_faction_base(side, fx(-17500.0f), fx(-1500.0f));
    test_access(s).set_reinforcement_resources(side, fx_amount(5000.0f), fx_amount(static_cast<float>(fuel_in_store)));
    const auto unit = static_cast<EntityId>(test_access(s).create_unit_with_type(fx(-17000.0f), fx(-1500.0f), UnitType::INDUSTRIAL_ENGINEERING, side));
    check(s.issue_move_commands({unit}, side, fx(-9000.0f), fx(-1500.0f), fx(3.0f)) == 1, "the vehicle sets off");
    for (int tick = 0; tick < 20 * 600; ++tick) s.step();
    return {Amount::from_int(fuel_in_store) - test_access(s).production_manager().storages().at(post).tactical.fuel.current, fl(s.get_unit_x(unit))};
}
}  // namespace

TEST(driving_costs_the_same_fuel_however_full_the_store_is) {
    const Drive low = drive_with(3000), middle = drive_with(5000), full = drive_with(9000);
    check(low.x == middle.x && low.x == full.x && low.x > -13000.0f, "the same long trip each time");
    check(low.taken == middle.taken && low.taken == full.taken, "the same fuel, to the millionth");
    // 4 units of fuel a kilometre.
    const Amount due = fx_amount((low.x + 17000.0f) / 250.0f);
    check(mow::sim::abs(low.taken - due) < Amount::from_ratio(1, 100), "and it is the fuel_per_km rate");
}

// Command posts and mod units have UnitData with no type (-1). The fuel burn used that as an index
// into its table of burn rates and read the memory before the table.
TEST(a_vehicle_with_no_unit_type_burns_no_fuel) {
    Simulation s;
    test_access(s).configure_world_size(fx(40000.0f), fx(40000.0f));
    s.start();
    test_access(s).enable_ai(false);
    test_access(s).set_ground_fuel_burn(true);
    const auto side = FactionId::ELITE_PRECISION;
    const EntityId post = test_access(s).create_faction_base(side, fx(-17500.0f), fx(-1500.0f));
    test_access(s).set_reinforcement_resources(side, fx_amount(5000.0f), fx_amount(5000.0f));
    const EntityId unit = test_access(s).create_unit(fx(-17000.0f), fx(-1500.0f)).id;   // an Elite unit
    test_access(s).component_manager().add_component(unit, UnitData{Fixed::from_int(10), Fixed::from_int(40)});
    check(s.issue_move_commands({unit}, side, fx(-16000.0f), fx(-1500.0f), fx(3.0f)) == 1, "the vehicle sets off");
    for (int tick = 0; tick < 20 * 120; ++tick) s.step();
    check(fl(s.get_unit_x(unit)) > -16900.0f, "it drives");
    check(test_access(s).production_manager().storages().at(post).tactical.fuel.current == Amount::from_int(5000), "and takes no fuel");
}

TEST(a_structure_paid_for_as_it_is_built_costs_exactly_its_price) {
    Simulation s;
    test_access(s).configure_world_size(fx(40000.0f), fx(40000.0f));
    test_access(s).configure_theater_landmasses(fx(-12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f), fx(12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f));
    s.start();
    test_access(s).enable_ai(false);
    const auto side = FactionId::ELITE_PRECISION;
    const EntityId post = test_access(s).create_faction_base(side, fx(-17500.0f), fx(-1500.0f));
    auto& store = test_access(s).production_manager().storages().at(post).tactical;
    // A large store, where floating point could no longer hold the small charges.
    store.materials.max = Amount::from_int(100000);
    store.materials.current = Amount::from_int(31000);
    check(test_access(s).production_manager().queue_structure(post, side, 2, fx(-15000.0f), fx(-1500.0f)), "an airfield is queued");   // 600 Materials, 36 s
    Amount previous = store.materials.current;
    for (int tick = 0; tick < 20 * 40; ++tick) {
        s.step();
        const Amount now = test_access(s).production_manager().storages().at(post).tactical.materials.current;
        check(now <= previous, "never a refund part way");
        previous = now;
    }
    check(test_access(s).production_manager().production_lines().at(post).queue.empty(), "it is built");
    check(previous == Amount::from_int(31000 - 600), "and has cost 600 Materials exactly");
}

TEST(a_ship_with_a_huge_bunker_still_burns_its_fuel) {
    // Freighters carry 100,000 and burn 0.001 a second. A floating-point tank that large could not
    // record so small a burn, so they never used any.
    ComponentManager components;
    LogisticsRig logistics;
    logistics.set_component_manager(&components);
    const Amount bunker = Amount::from_int(100000);
    components.add_component<NavalVessel>(7, NavalVessel{rts::Fixed::zero(), rts::Fixed::zero(), bunker, bunker, fx_amount(0.001f), false});
    for (int tick = 0; tick < 20 * 300; ++tick) logistics.update_naval_endurance(7);
    check(bunker - components.get_component<NavalVessel>(7)->fuel == Amount::from_ratio(3, 10), "five minutes burns exactly 0.3");
}

TEST(an_aircraft_runs_dry_on_the_exact_tick) {
    ComponentManager components;
    LogisticsRig logistics;
    logistics.set_component_manager(&components);
    Aircraft craft{};
    craft.fuel = fx_amount(3.7f);                      // exactly a hundred seconds of flying
    craft.fuel_consumption_rate = fx_amount(0.037f);
    craft.status = Aircraft::Status::AIRBORNE;
    components.add_component<Aircraft>(3, craft);
    for (int tick = 1; tick < 2000; ++tick) logistics.update_aircraft_endurance(3);
    check(components.get_component<Aircraft>(3)->status == Aircraft::Status::AIRBORNE, "still flying after 1999 ticks");
    logistics.update_aircraft_endurance(3);
    check(components.get_component<Aircraft>(3)->status == Aircraft::Status::CRASHED, "dry on tick 2000, not a tick late");
}

TEST(weapon_damage_is_read_from_the_data_as_the_exact_decimal) {
    // 77.6 held as a float is already 77.599998, so damage never passes through one.
    int decimals = 0, heaviest = 0;
    for (const auto& [type, prototype] : get_unit_prototypes()) {
        const std::int64_t raw = prototype.weapon.damage.raw();
        check(raw % 10000 == 0, "the data has at most two decimals, and they all survive");
        decimals += raw % 1000000 != 0 ? 1 : 0;
        heaviest += prototype.weapon.damage == Amount::from_ratio(776, 10) ? 1 : 0;
    }
    check(decimals > 0 && heaviest > 0, "the data really has decimals, 77.6 among them");
}

TEST(the_shot_that_should_destroy_a_target_does) {
    // A brigade's 8,100 hit points are exactly 750 shots of 10.8. Floating point left it 0.059
    // alive after the 750th.
    ComponentManager components;
    SpatialGrid grid(Fixed::from_int(10));
    components.add_component(EntityId{1}, Position{fx(5), fx(0), fx(0)});
    components.add_component(EntityId{1}, Health{fx_amount(8100), fx_amount(8100)});
    components.add_component(EntityId{1}, Faction{FactionId::MASS_WARFARE});
    grid.insert(1, fx(5), fx(0));
    ShellRig shells(1);
    for (int shot = 1; shot <= 750; ++shot) {
        check(!components.get_component<Health>(1)->is_dead, "still standing before its last shot");
        fire_shell(shells, 0.0f, 0.0f, 1.0f, 0.0f, 200.0f, fx_data_amount(10.8), 0.0f, 3.0f, FactionId::ELITE_PRECISION);
        shells.update(grid, components);
    }
    check(components.get_component<Health>(1)->is_dead && components.get_component<Health>(1)->current == Amount::zero(),
          "the 750th shot destroys it");
}

TEST(todays_unit_data_and_map_values_become_exact_amounts) {
    for (const int whole : {0, 1, 260, 300, 7800, 10000, 50000}) check(fx_amount(static_cast<float>(whole)) == Amount::from_int(whole), "whole numbers");
    check(fx_amount(0.1f) == Amount::from_ratio(1, 10) && fx_amount(0.5f) == Amount::from_ratio(1, 2), "the short decimals");
    check(fx_amount(-12.25f) == Amount::from_ratio(-1225, 100), "negative too");
    // Burn rates and tank sizes, to their decimals.
    check(fx_amount(0.001f) == Amount::from_ratio(1, 1000) && fx_amount(0.05f) == Amount::from_ratio(5, 100) &&
              fx_amount(100000.0f) == Amount::from_int(100000), "rates and the largest tank");
    for (const auto& [type, prototype] : get_unit_prototypes()) {
        const Amount list = prototype.material_cost;
        check(list == Amount::from_int(list.round_int()), "every list price is a whole number");
        check(fx_amount(fl(list)) == list, "and survives the trip through the numbers the views take");
    }
}
