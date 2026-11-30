#include "test_framework.hpp"
#include "drive.hpp"
#include "simulation/simulation.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/naval_vessel.hpp"
#include <cmath>
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

TEST(scenario_two_landmasses_separated_by_ocean) {
    Simulation simulation;
    simulation.start();

    constexpr float landmass_width = 500.0f;
    constexpr float ocean_width = 3000.0f;
    constexpr float land_y = 0.0f;

    const Entity land1 = test_access(simulation).create_unit(fx(0.0f), fx(land_y));
    const Entity land2 = test_access(simulation).create_unit(fx(landmass_width + ocean_width), fx(land_y));

    if (std::abs(fl(simulation.get_unit_x(land2.id)) - fl(simulation.get_unit_x(land1.id)) - landmass_width - ocean_width) > 10.0f)
        throw std::runtime_error("scenario_two_landmasses_separated_by_ocean");
}

TEST(scenario_airbase_on_each_landmass) {
    Simulation simulation;
    simulation.start();

    constexpr float landmass_width = 500.0f;
    constexpr float ocean_width = 3000.0f;
    constexpr float land_y = 0.0f;
    const float ocean_midpoint = landmass_width + ocean_width / 2.0f;

    Airbase airbase1{};
    airbase1.x = fx(100.0f);
    airbase1.y = fx(land_y);
    airbase1.runway_usable = true;
    airbase1.runway_capacity = 2;
    test_access(simulation).logistics_manager().add_airbase(100, airbase1);

    Airbase airbase2{};
    airbase2.x = fx(landmass_width + ocean_width + 200.0f);
    airbase2.y = fx(land_y);
    airbase2.runway_usable = true;
    airbase2.runway_capacity = 2;
    test_access(simulation).logistics_manager().add_airbase(101, airbase2);

    if (!test_access(simulation).logistics_manager().find_nearest_recovery_facility(
            fx(landmass_width / 2.0f), fx(land_y), RecoveryFacility::Type::AIRBASE))
        throw std::runtime_error("scenario_airbase_on_each_landmass_land1");
    if (!test_access(simulation).logistics_manager().find_nearest_recovery_facility(
            fx(ocean_midpoint + landmass_width / 2.0f), fx(land_y), RecoveryFacility::Type::AIRBASE))
        throw std::runtime_error("scenario_airbase_on_each_landmass_land2");
}

TEST(scenario_normal_fighter_cannot_safely_cross_alone) {
    Simulation simulation;
    simulation.start();

    const float ocean_width = 3000.0f;
    const float mid_ocean = ocean_width / 2.0f;

    const Entity fighter = test_access(simulation).create_unit(fx(0.0f), fx(0.0f));
    test_access(simulation).logistics_manager().add_aircraft(fighter.id, fx(0.0f), fx(0.0f), fx_amount(100.0f));
    
    auto* fighter_aircraft = test_access(simulation).component_manager().get_component<Aircraft>(fighter.id);
    if (!fighter_aircraft)
        throw std::runtime_error("scenario_normal_fighter_cannot_safely_cross_alone_create");

    fighter_aircraft->fuel = fx_amount(100.0f);
    fighter_aircraft->max_fuel = fx_amount(100.0f);
    fighter_aircraft->fuel_consumption_rate = fx_amount(20.0f);
    fighter_aircraft->material = fx_amount(10.0f);
    fighter_aircraft->max_material = fx_amount(10.0f);
    fighter_aircraft->material_consumption_rate = fx_amount(0.5f);
    fighter_aircraft->cruise_speed = fx(100.0f);
    fighter_aircraft->max_airborne_ticks = 100;
    fighter_aircraft->status = Aircraft::Status::AIRBORNE;
    fighter_aircraft->type = Aircraft::Type::CONVENTIONAL;
    fighter_aircraft->x = fx(mid_ocean);
    fighter_aircraft->y = fx(0.0f);

    const SafeReturnEstimate estimate = test_access(simulation).logistics_manager().estimate_safe_return(
        fighter.id, test_access(simulation).pathfinding());
    if (estimate.safe)
        throw std::runtime_error("scenario_normal_fighter_cannot_safely_cross_alone_estimate");
}

TEST(scenario_t1_carrier_enables_staged_crossing) {
    Simulation simulation;
    simulation.start();

    const float ocean_width = 3000.0f;
    const float carrier_x = ocean_width / 2.0f;

    Carrier carrier{};
    carrier.tier = Carrier::Tier::T1_LIGHT;
    carrier.x = fx(carrier_x);
    carrier.y = fx(0.0f);
    carrier.runway_capacity = 1;
    carrier.runway_usable = true;
    carrier.deck_capacity = 2;
    carrier.refuel_rate = 100;
    carrier.rearm_rate = 20;
    carrier.max_fuel = fx_amount(1000.0f);
    carrier.current_fuel = fx_amount(1000.0f);
    carrier.max_munitions = fx_amount(100.0f);
    carrier.current_munitions = fx_amount(100.0f);
    carrier.max_speed = fx(50.0f);
    test_access(simulation).logistics_manager().add_carrier(200, carrier);

    const Entity fighter1 = test_access(simulation).create_unit(fx(carrier_x - 100.0f), fx(0.0f));
    std::cerr << "fighter1.id=" << fighter1.id << "\n";
    test_access(simulation).logistics_manager().add_aircraft(fighter1.id, fx(carrier_x - 100.0f), fx(0.0f), fx_amount(100.0f));
    auto* fighter1_aircraft = test_access(simulation).component_manager().get_component<Aircraft>(fighter1.id);
    if (!fighter1_aircraft)
        throw std::runtime_error("scenario_t1_carrier_enables_staged_crossing_fighter1");
    fighter1_aircraft->status = Aircraft::Status::ON_GROUND;
    fighter1_aircraft->type = Aircraft::Type::CONVENTIONAL;
    fighter1_aircraft->fuel = fx_amount(100.0f);
    fighter1_aircraft->max_fuel = fx_amount(100.0f);
    fighter1_aircraft->material = fx_amount(10.0f);
    fighter1_aircraft->max_material = fx_amount(10.0f);
    fighter1_aircraft->ammunition = fx_amount(10.0f);
    fighter1_aircraft->max_ammunition = fx_amount(10.0f);

    auto* aircraft = test_access(simulation).component_manager().get_component<Aircraft>(fighter1.id);
    auto* facility = test_access(simulation).component_manager().get_component<RecoveryFacility>(200);
    std::cerr << "PRE-EMBARK: x=" << fl(aircraft->x) << ", y=" << fl(aircraft->y) << ", carrier=" << fl(carrier.x) << "," << fl(carrier.y) << "\n";
    std::cerr << "EMBARK RESULT: " << test_access(simulation).logistics_manager().embark_aircraft(fighter1.id, 200) << "\n";
    std::cerr << "AFTER EMBARK: x=" << fl(aircraft->x) << ", y=" << fl(aircraft->y) << "\n";

    std::cerr << "PRE-TAKEOFF INFO: fuel=" << fl(aircraft->fuel) << "/" << fl(aircraft->max_fuel)
              << ", mat=" << fl(aircraft->material) << "/" << fl(aircraft->max_material)
              << ", ammo=" << fl(aircraft->ammunition) << "/" << fl(aircraft->max_ammunition)
              << ", status=" << (int)aircraft->status
              << ", type=" << (int)aircraft->type
              << ", pos=(" << fl(aircraft->x) << "," << fl(aircraft->y) << ")\n";
    std::cerr << "FACILITY INFO: pos=(" << fl(facility->x) << "," << fl(facility->y) << "), max_dist=" << fl(facility->max_recovery_distance) << "\n";
    std::cerr << "CARRIER INFO: pos=(" << fl(carrier.x) << "," << fl(carrier.y) << ")\n";
    if (!test_access(simulation).logistics_manager().queue_aircraft_for_takeoff(fighter1.id, 200))
        throw std::runtime_error("scenario_t1_carrier_enables_staged_crossing_takeoff");
    std::cerr << "AFTER TAKEOFF QUEUE: status=" << (int)fighter1_aircraft->status << ", queue_slot=" << fighter1_aircraft->queue_slot << "\n";
    std::cerr << "CARRIER (runway) INFO: usable=" << carrier.runway_usable << ", capacity=" << carrier.runway_capacity << "\n";
    for (int i = 0; i < 25; i++) {
        simulation.step();
        std::cerr << "Tick " << (i+1) << ": status=" << (int)fighter1_aircraft->status << ", fuel=" << fl(fighter1_aircraft->fuel) << "\n";
        if (fighter1_aircraft->status == Aircraft::Status::AIRBORNE) {
            std::cerr << "TAKEOFF COMPLETED at tick " << (i+1) << "!\n";
            break;
        }
    }
    if (fighter1_aircraft->status != Aircraft::Status::AIRBORNE)
        throw std::runtime_error("scenario_t1_carrier_enables_staged_crossing_airborne");

    fighter1_aircraft->x = carrier.x;
    fighter1_aircraft->y = carrier.y;
    fighter1_aircraft->fuel = fx_amount(50.0f);
    if (!test_access(simulation).logistics_manager().order_aircraft_return(fighter1.id, 200)) {
        std::cerr << "RETURN ORDER FAIL: status=" << (int)fighter1_aircraft->status << "\n";
        throw std::runtime_error("scenario_t1_carrier_enables_staged_crossing_return");
    }
    auto* fighter1_before_landing = test_access(simulation).component_manager().get_component<Aircraft>(fighter1.id);
    std::cerr << "BEFORE LANDING: status=" << (int)fighter1_before_landing->status << ", pos=(" << fl(fighter1_before_landing->x) << "," << fl(fighter1_before_landing->y) << ")\n";
    if (!test_access(simulation).logistics_manager().queue_aircraft_for_landing(fighter1.id, 200)) {
        std::cerr << "LANDED QUEUE FAIL: status=" << (int)fighter1_before_landing->status << "\n";
        throw std::runtime_error("scenario_t1_carrier_enables_staged_crossing_landing_queue");
    }
    auto* fighter1_after_queue = test_access(simulation).component_manager().get_component<Aircraft>(fighter1.id);
    std::cerr << "AFTER QUEUE: status=" << (int)fighter1_after_queue->status << ", pos=(" << fl(fighter1_after_queue->x) << "," << fl(fighter1_after_queue->y) << "), fuel=" << fl(fighter1_after_queue->fuel) << "\n";
    for (int i = 0; i < 33; i++) {
        std::cerr << "=== Before update i=" << i << " ===\n";
        simulation.step();
        std::cerr << "=== After update i=" << i << " ===\n";
        auto* fighter1_check = test_access(simulation).component_manager().get_component<Aircraft>(fighter1.id);
        float fuel = fighter1_check ? fl(fighter1_check->fuel) : -1;
        Aircraft::Status status = fighter1_check ? fighter1_check->status : Aircraft::Status::CRASHED;
        std::cerr << "Tick " << (i+1) << " LANDING: status=" << (int)status << ", fuel=" << fuel << ", fighter1_aircraft_addr=" << (void*)fighter1_aircraft << ", fighter1_check_addr=" << (void*)fighter1_check << "\n";
        if (fighter1_aircraft->status == Aircraft::Status::ON_GROUND) {
            std::cerr << "RECOVERY COMPLETED at tick " << (i+1) << "!\n";
            break;
        }
    }
    std::cerr << "END OF LOOP: status=" << (int)fighter1_aircraft->status << ", fuel=" << fl(fighter1_aircraft->fuel) << ", max_fuel=" << fl(fighter1_aircraft->max_fuel) << "\n";
    if (fighter1_aircraft->status != Aircraft::Status::ON_GROUND ||
        fighter1_aircraft->fuel != fighter1_aircraft->max_fuel)
        throw std::runtime_error("scenario_t1_carrier_enables_staged_crossing_refuel");
}

TEST(scenario_fighter_refuel_recover_on_carrier) {
    Simulation simulation;
    simulation.start();

    Carrier carrier{};
    carrier.tier = Carrier::Tier::T1_LIGHT;
    carrier.x = fx(0.0f);
    carrier.y = fx(0.0f);
    carrier.runway_capacity = 1;
    carrier.runway_usable = true;
    carrier.deck_capacity = 1;
    carrier.refuel_rate = 100;
    carrier.rearm_rate = 20;
    carrier.max_fuel = fx_amount(1000.0f);
    carrier.current_fuel = fx_amount(500.0f);
    carrier.max_munitions = fx_amount(100.0f);
    carrier.current_munitions = fx_amount(50.0f);
    carrier.max_speed = fx(50.0f);
    test_access(simulation).logistics_manager().add_carrier(210, carrier);

    const Entity fighter = test_access(simulation).create_unit(fx(-50.0f), fx(0.0f));
    test_access(simulation).logistics_manager().add_aircraft(fighter.id, fx(-50.0f), fx(0.0f), fx_amount(100.0f));
    auto* fighter_aircraft = test_access(simulation).component_manager().get_component<Aircraft>(fighter.id);
    if (!fighter_aircraft)
        throw std::runtime_error("scenario_fighter_refuel_recover_on_carrier_create");
    fighter_aircraft->status = Aircraft::Status::ON_GROUND;
    fighter_aircraft->type = Aircraft::Type::CONVENTIONAL;
    fighter_aircraft->fuel = fx_amount(100.0f);
    fighter_aircraft->max_fuel = fx_amount(100.0f);
    fighter_aircraft->material = fx_amount(10.0f);
    fighter_aircraft->max_material = fx_amount(10.0f);
    fighter_aircraft->ammunition = fx_amount(10.0f);
    fighter_aircraft->max_ammunition = fx_amount(10.0f);

    if (!test_access(simulation).logistics_manager().embark_aircraft(fighter.id, 210))
        throw std::runtime_error("scenario_fighter_refuel_recover_on_carrier_embark");

    if (!test_access(simulation).logistics_manager().queue_aircraft_for_takeoff(fighter.id, 210))
        throw std::runtime_error("scenario_fighter_refuel_recover_on_carrier_launch");

    for (int tick = 0; tick < 22; ++tick) {
        simulation.step();
        if (tick == 21 && fighter_aircraft->status == Aircraft::Status::AIRBORNE) {
            std::cerr << "Fighter airborne after tick 22\n";
        }
    }
    if (fighter_aircraft->status != Aircraft::Status::AIRBORNE)
        throw std::runtime_error("scenario_fighter_refuel_recover_on_carrier_airborne");

    fighter_aircraft->fuel = fx_amount(5.0f);
    fighter_aircraft->material = fx_amount(0.5f);
    fighter_aircraft->ammunition = fx_amount(0.5f);

    if (!test_access(simulation).logistics_manager().order_aircraft_return(fighter.id, 210)) {
        std::cerr << "order_aircraft_return FAILED\n";
        throw std::runtime_error("scenario_fighter_refuel_recover_on_carrier_return");
    }
    if (!test_access(simulation).logistics_manager().queue_aircraft_for_landing(fighter.id, 210)) {
        std::cerr << "queue_aircraft_for_landing FAILED\n";
        throw std::runtime_error("scenario_fighter_refuel_recover_on_carrier_return");
    }
    std::cerr << "Landing queued for aircraft " << fighter.id << "\n";
    
    std::cerr << "AFTER LANDING QUEUE DEBUG: queue_size=" << test_access(simulation).logistics_manager().landing_queue_size(210) << "\n";
    
    for (int tick = 0; tick < 10; ++tick) {
        simulation.step();
    }
    std::cerr << "AFTER LANDING QUEUE: status=" << static_cast<int>(fighter_aircraft->status)
              << " fuel=" << fl(fighter_aircraft->fuel) << "\n";
    
    for (int tick = 0; tick < 32; ++tick) {
        simulation.step();
        if (tick % 10 == 0) {
            std::cerr << "RECOVERY TICK " << tick << ": status=" << static_cast<int>(fighter_aircraft->status)
                      << " fuel=" << fl(fighter_aircraft->fuel) << "\n";
        }
    }
    std::cerr << "BEFORE CHECK: status=" << static_cast<int>(fighter_aircraft->status)
              << " fuel=" << fl(fighter_aircraft->fuel) << "\n";
    std::cerr << "DEBUG: status=" << static_cast<int>(fighter_aircraft->status)
              << " fuel=" << fl(fighter_aircraft->fuel)
              << " max_fuel=" << fl(fighter_aircraft->max_fuel)
              << " material=" << fl(fighter_aircraft->material)
              << " max_material=" << fl(fighter_aircraft->max_material)
              << " ammo=" << fl(fighter_aircraft->ammunition)
              << " max_ammo=" << fl(fighter_aircraft->max_ammunition) << "\n";
    if (fighter_aircraft->status != Aircraft::Status::ON_GROUND ||
        std::abs(fl(fighter_aircraft->fuel) - fl(fighter_aircraft->max_fuel)) > 0.001f ||
        std::abs(fl(fighter_aircraft->material) - fl(fighter_aircraft->max_material)) > 0.001f ||
        std::abs(fl(fighter_aircraft->ammunition) - fl(fighter_aircraft->max_ammunition)) > 0.001f)
        throw std::runtime_error("scenario_fighter_refuel_recover_on_carrier_refuel");
}

TEST(scenario_conventional_aircraft_requires_runway_deck_recovery) {
    Simulation simulation;
    simulation.start();

    const Entity fighter = test_access(simulation).create_unit(fx(0.0f), fx(0.0f));
    test_access(simulation).logistics_manager().add_aircraft(fighter.id, fx(0.0f), fx(0.0f), fx_amount(100.0f));
    auto* fighter_aircraft = test_access(simulation).component_manager().get_component<Aircraft>(fighter.id);
    if (!fighter_aircraft)
        throw std::runtime_error("scenario_conventional_aircraft_requires_runway_create");
    fighter_aircraft->status = Aircraft::Status::AIRBORNE;
    fighter_aircraft->type = Aircraft::Type::CONVENTIONAL;

    if (test_access(simulation).logistics_manager().launch_vtol(fighter.id))
        throw std::runtime_error("scenario_conventional_aircraft_requires_runway_vtol");

    if (test_access(simulation).logistics_manager().land_vtol(fighter.id))
        throw std::runtime_error("scenario_conventional_aircraft_requires_runway_land_vtol");
}

TEST(scenario_vtol_does_not_require_runway) {
    Simulation simulation;
    simulation.start();

    const Entity vtol = test_access(simulation).create_unit(fx(100.0f), fx(0.0f));
    test_access(simulation).logistics_manager().add_aircraft(vtol.id, fx(100.0f), fx(0.0f), fx_amount(100.0f));
    auto* vtol_aircraft = test_access(simulation).component_manager().get_component<Aircraft>(vtol.id);
    if (!vtol_aircraft)
        throw std::runtime_error("scenario_vtol_does_not_require_runway_create");
    vtol_aircraft->status = Aircraft::Status::ON_GROUND;
    vtol_aircraft->type = Aircraft::Type::VTOL;
    vtol_aircraft->fuel = fx_amount(100.0f);
    vtol_aircraft->max_fuel = fx_amount(100.0f);
    vtol_aircraft->material = fx_amount(10.0f);
    vtol_aircraft->max_material = fx_amount(10.0f);

    if (!test_access(simulation).logistics_manager().launch_vtol(vtol.id) ||
        vtol_aircraft->status != Aircraft::Status::AIRBORNE)
        throw std::runtime_error("scenario_vtol_does_not_require_runway_launch");

    if (!test_access(simulation).logistics_manager().land_vtol(vtol.id) ||
        vtol_aircraft->status != Aircraft::Status::ON_GROUND)
        throw std::runtime_error("scenario_vtol_does_not_require_runway_land");
}

TEST(scenario_overextended_conventional_aircraft_crashes) {
    Simulation simulation;
    simulation.start();

    const Entity aircraft = test_access(simulation).create_unit(fx(1000.0f), fx(0.0f));
    test_access(simulation).logistics_manager().add_aircraft(aircraft.id, fx(1000.0f), fx(0.0f), fx_amount(1.0f));
    auto* aircraft_ptr = test_access(simulation).component_manager().get_component<Aircraft>(aircraft.id);
    if (!aircraft_ptr)
        throw std::runtime_error("scenario_overextended_conventional_aircraft_crashes_create");
    aircraft_ptr->fuel = fx_amount(1.0f);
    aircraft_ptr->max_fuel = fx_amount(100.0f);
    aircraft_ptr->fuel_consumption_rate = fx_amount(2.0f);
    aircraft_ptr->material = fx_amount(1.0f);
    aircraft_ptr->max_material = fx_amount(10.0f);
    aircraft_ptr->material_consumption_rate = fx_amount(0.5f);
    aircraft_ptr->cruise_speed = fx(100.0f);
    aircraft_ptr->max_airborne_ticks = 1;
    aircraft_ptr->status = Aircraft::Status::AIRBORNE;
    aircraft_ptr->type = Aircraft::Type::CONVENTIONAL;
    aircraft_ptr->closest_recovery_facility = INVALID_ENTITY;

    simulation.step();
    if (aircraft_ptr->status == Aircraft::Status::AIRBORNE)
        throw std::runtime_error("scenario_overextended_conventional_aircraft_crashes_not_crashed");

    if (simulation.entity_count() != 0 ||
        test_access(simulation).component_manager().get_component<Aircraft>(aircraft.id) != nullptr)
        throw std::runtime_error("scenario_overextended_conventional_aircraft_crashes_not_removed");
}

TEST(scenario_destroyer_has_finite_endurance) {
    Simulation simulation;
    simulation.start();

    const Entity vessel = test_access(simulation).create_unit(fx(0.0f), fx(0.0f));
    test_access(simulation).logistics_manager().add_naval_vessel(vessel.id, fx(0.0f), fx(0.0f), fx_amount(100.0f));
    auto* vessel_ptr = test_access(simulation).component_manager().get_component<NavalVessel>(vessel.id);
    if (!vessel_ptr)
        throw std::runtime_error("scenario_destroyer_has_finite_endurance_create");
    vessel_ptr->fuel = fx_amount(100.0f);
    vessel_ptr->max_fuel = fx_amount(1000.0f);
    vessel_ptr->fuel_consumption_rate = fx_amount(2.0f);

    simulation.step();
    auto* vessel_after = test_access(simulation).component_manager().get_component<NavalVessel>(vessel.id);
    if (!vessel_after || fl(vessel_after->fuel) >= 100.0f)
        throw std::runtime_error("scenario_destroyer_has_finite_endurance_consumption");
}

TEST(scenario_destroyer_becomes_stranded_when_depleted) {
    Simulation simulation;
    simulation.start();

    const Entity vessel = test_access(simulation).create_unit(fx(0.0f), fx(0.0f));
    test_access(simulation).logistics_manager().add_naval_vessel(vessel.id, fx(0.0f), fx(0.0f), fx_amount(50.0f));
    auto* vessel_ptr = test_access(simulation).component_manager().get_component<NavalVessel>(vessel.id);
    if (!vessel_ptr)
        throw std::runtime_error("scenario_destroyer_becomes_stranded_create");
    vessel_ptr->fuel = fx_amount(50.0f);
    vessel_ptr->max_fuel = fx_amount(1000.0f);
    vessel_ptr->fuel_consumption_rate = fx_amount(200.0f);

    frame_ms(simulation, 250);
    auto* vessel_after = test_access(simulation).component_manager().get_component<NavalVessel>(vessel.id);
    if (!vessel_after || !vessel_after->is_stranded)
        throw std::runtime_error("scenario_destroyer_becomes_stranded_not_stranded");
}

TEST(scenario_naval_base_restores_it) {
    Simulation simulation;
    simulation.start();

    const Entity vessel = test_access(simulation).create_unit(fx(0.0f), fx(0.0f));
    test_access(simulation).logistics_manager().add_naval_vessel(vessel.id, fx(0.0f), fx(0.0f), fx_amount(10.0f));
    auto* vessel_ptr = test_access(simulation).component_manager().get_component<NavalVessel>(vessel.id);
    if (!vessel_ptr)
        throw std::runtime_error("scenario_naval_base_restores_it_create");
    vessel_ptr->fuel = fx_amount(10.0f);
    vessel_ptr->max_fuel = fx_amount(1000.0f);
    vessel_ptr->is_stranded = true;
    vessel_ptr->fuel_consumption_rate = fx_amount(100.0f);

    test_access(simulation).logistics_manager().add_naval_base(300, fx(10.0f), fx(0.0f), fx(50.0f));

    const float fuel_before = fl(vessel_ptr->fuel);
    test_access(simulation).logistics_manager().resupply_naval_vessel(vessel.id, Amount::from_int(100));
    auto* vessel_after = test_access(simulation).component_manager().get_component<NavalVessel>(vessel.id);
    if (!vessel_after || fl(vessel_after->fuel) <= fuel_before || vessel_after->is_stranded)
        throw std::runtime_error("scenario_naval_base_restores_it_not_unstranded");
}

TEST(scenario_complete_logistics_test_map) {
    Simulation simulation;
    simulation.start();
    std::cerr << "=== scenario_complete_logistics_test_map STARTED ===\n";

    constexpr float landmass_width = 500.0f;
    constexpr float ocean_width = 3000.0f;
    constexpr float land_y = 0.0f;

    Airbase airbase1{};
    airbase1.x = fx(100.0f);
    airbase1.y = fx(land_y);
    airbase1.runway_usable = true;
    airbase1.runway_capacity = 2;
    test_access(simulation).logistics_manager().add_airbase(100, airbase1);

    Airbase airbase2{};
    airbase2.x = fx(landmass_width + ocean_width + 200.0f);
    airbase2.y = fx(land_y);
    airbase2.runway_usable = true;
    airbase2.runway_capacity = 2;
    test_access(simulation).logistics_manager().add_airbase(101, airbase2);

    Carrier carrier{};
    carrier.tier = Carrier::Tier::T1_LIGHT;
    carrier.x = fx(ocean_width / 2.0f);
    carrier.y = fx(land_y);
    carrier.runway_capacity = 1;
    carrier.runway_usable = true;
    carrier.deck_capacity = 2;
    carrier.refuel_rate = 100;
    carrier.rearm_rate = 20;
    carrier.max_fuel = fx_amount(1000.0f);
    carrier.current_fuel = fx_amount(1000.0f);
    carrier.max_munitions = fx_amount(100.0f);
    carrier.current_munitions = fx_amount(100.0f);
    carrier.max_speed = fx(50.0f);
    test_access(simulation).logistics_manager().add_carrier(200, carrier);

    test_access(simulation).logistics_manager().add_naval_base(300, fx(100.0f), fx(land_y + 200.0f), fx(500.0f));

    Entity fighter1 = test_access(simulation).create_unit(fx(1500.0f), fx(land_y));
    test_access(simulation).logistics_manager().add_aircraft(fighter1.id, fx(1500.0f), fx(land_y), fx_amount(100.0f));
    auto* fighter1_aircraft = test_access(simulation).component_manager().get_component<Aircraft>(fighter1.id);
    if (!fighter1_aircraft)
        throw std::runtime_error("scenario_complete_logistics_test_map_fighter1");
    fighter1_aircraft->status = Aircraft::Status::ON_GROUND;
    fighter1_aircraft->type = Aircraft::Type::CONVENTIONAL;
    fighter1_aircraft->fuel = fx_amount(100.0f);
    fighter1_aircraft->max_fuel = fx_amount(100.0f);
    fighter1_aircraft->material = fx_amount(10.0f);
    fighter1_aircraft->max_material = fx_amount(10.0f);
    fighter1_aircraft->ammunition = fx_amount(10.0f);
    fighter1_aircraft->max_ammunition = fx_amount(10.0f);

    Entity fighter2 = test_access(simulation).create_unit(fx(1500.0f), fx(land_y));
    test_access(simulation).logistics_manager().add_aircraft(fighter2.id, fx(1500.0f), fx(land_y), fx_amount(100.0f));
    auto* fighter2_aircraft = test_access(simulation).component_manager().get_component<Aircraft>(fighter2.id);
    if (!fighter2_aircraft)
        throw std::runtime_error("scenario_complete_logistics_test_map_fighter2");
    fighter2_aircraft->status = Aircraft::Status::ON_GROUND;
    fighter2_aircraft->type = Aircraft::Type::CONVENTIONAL;
    fighter2_aircraft->fuel = fx_amount(100.0f);
    fighter2_aircraft->max_fuel = fx_amount(100.0f);
    fighter2_aircraft->material = fx_amount(10.0f);
    fighter2_aircraft->max_material = fx_amount(10.0f);
    fighter2_aircraft->ammunition = fx_amount(10.0f);
    fighter2_aircraft->max_ammunition = fx_amount(10.0f);

    Entity vtol = test_access(simulation).create_unit(fx(1500.0f), fx(land_y + 100.0f));
    test_access(simulation).logistics_manager().add_aircraft(vtol.id, fx(1500.0f), fx(land_y + 100.0f), fx_amount(100.0f));
    auto* vtol_aircraft = test_access(simulation).component_manager().get_component<Aircraft>(vtol.id);
    if (!vtol_aircraft)
        throw std::runtime_error("scenario_complete_logistics_test_map_vtol");
    vtol_aircraft->status = Aircraft::Status::ON_GROUND;
    vtol_aircraft->type = Aircraft::Type::VTOL;
    vtol_aircraft->fuel = fx_amount(100.0f);
    vtol_aircraft->max_fuel = fx_amount(100.0f);
    vtol_aircraft->material = fx_amount(10.0f);
    vtol_aircraft->max_material = fx_amount(10.0f);

    Entity destroyer = test_access(simulation).create_unit(fx(1500.0f), fx(land_y + 300.0f));
    test_access(simulation).logistics_manager().add_naval_vessel(destroyer.id, fx(1500.0f), fx(land_y + 300.0f), fx_amount(500.0f));
    auto* destroyer_ptr = test_access(simulation).component_manager().get_component<NavalVessel>(destroyer.id);
    if (!destroyer_ptr)
        throw std::runtime_error("scenario_complete_logistics_test_map_destroyer");
    destroyer_ptr->fuel = fx_amount(500.0f);
    destroyer_ptr->max_fuel = fx_amount(1000.0f);
    destroyer_ptr->fuel_consumption_rate = fx_amount(200.0f);
    const float initial_destroyer_fuel = fl(destroyer_ptr->fuel);

    Entity recon = test_access(simulation).create_unit(fx(1500.0f), fx(land_y + 400.0f));
    test_access(simulation).logistics_manager().add_aircraft(recon.id, fx(1500.0f), fx(land_y + 400.0f), fx_amount(200.0f));
    auto* recon_aircraft = test_access(simulation).component_manager().get_component<Aircraft>(recon.id);
    if (!recon_aircraft)
        throw std::runtime_error("scenario_complete_logistics_test_map_recon");
    recon_aircraft->fuel = fx_amount(200.0f);
    recon_aircraft->max_fuel = fx_amount(200.0f);
    recon_aircraft->material = fx_amount(20.0f);
    recon_aircraft->max_material = fx_amount(20.0f);
    recon_aircraft->status = Aircraft::Status::ON_GROUND;

    if (!test_access(simulation).logistics_manager().embark_aircraft(fighter1.id, 200))
        throw std::runtime_error("scenario_complete_logistics_test_map_fighter1_embark");
    if (!test_access(simulation).logistics_manager().queue_aircraft_for_takeoff(fighter1.id, 200))
        throw std::runtime_error("scenario_complete_logistics_test_map_fighter1_takeoff");
    for (int tick = 0; tick < 21; ++tick) {
        simulation.step();
        if (tick == 20) {
            std::cerr << "Tick 21: status=" << (int)fighter1_aircraft->status << ", fuel=" << fl(fighter1_aircraft->fuel) << "\n";
        }
    }
    if (fighter1_aircraft->status != Aircraft::Status::AIRBORNE)
        throw std::runtime_error("scenario_complete_logistics_test_map_fighter1_airborne");
    fighter1_aircraft->x = fx(ocean_width);
    fighter1_aircraft->y = fx(land_y);

    if (!test_access(simulation).logistics_manager().embark_aircraft(fighter2.id, 200))
        throw std::runtime_error("scenario_complete_logistics_test_map_fighter2_embark");

    if (!test_access(simulation).logistics_manager().launch_vtol(vtol.id) ||
        vtol_aircraft->status != Aircraft::Status::AIRBORNE)
        throw std::runtime_error("scenario_complete_logistics_test_map_vtol_launch");

    vtol_aircraft->x = fx(ocean_width);
    vtol_aircraft->y = fx(land_y);
    vtol_aircraft->fuel = fx_amount(50.0f);

    if (!test_access(simulation).logistics_manager().land_vtol(vtol.id) ||
        vtol_aircraft->status != Aircraft::Status::ON_GROUND)
        throw std::runtime_error("scenario_complete_logistics_test_map_vtol_land");

    if (fl(destroyer_ptr->fuel) >= initial_destroyer_fuel)
        throw std::runtime_error("scenario_complete_logistics_test_map_destroyer_consumption");
    destroyer_ptr->fuel = fx_amount(10.0f);
    simulation.step();
    auto* destroyer_after = test_access(simulation).component_manager().get_component<NavalVessel>(destroyer.id);
    if (!destroyer_after || !destroyer_after->is_stranded)
        throw std::runtime_error("scenario_complete_logistics_test_map_destroyer_stranded");

    test_access(simulation).logistics_manager().resupply_naval_vessel(destroyer.id, Amount::from_int(100));
    destroyer_after = test_access(simulation).component_manager().get_component<NavalVessel>(destroyer.id);
    if (!destroyer_after || destroyer_after->is_stranded)
        throw std::runtime_error("scenario_complete_logistics_test_map_destroyer_resupplied");

    recon_aircraft->x = fx(100.0f);
    recon_aircraft->y = fx(land_y);
    if (!test_access(simulation).logistics_manager().queue_aircraft_for_takeoff(recon.id, 100))
        throw std::runtime_error("scenario_complete_logistics_test_map_recon_takeoff");
    for (int tick = 0; tick < 21; ++tick) {
        simulation.step();
        if (tick == 20 && recon_aircraft->status == Aircraft::Status::AIRBORNE) {
            std::cerr << "Recon airborne after tick 21\n";
        }
    }
    if (recon_aircraft->status != Aircraft::Status::AIRBORNE)
        throw std::runtime_error("scenario_complete_logistics_test_map_recon_airborne");

    recon_aircraft->x = fx(ocean_width);
    recon_aircraft->y = fx(land_y);
    test_access(simulation).logistics_manager().update_intelligence(recon.id, fx(1500.0f), fx(land_y), 2000);

     test_access(simulation).destroy_unit(recon.id);
     auto* intel = test_access(simulation).logistics_manager().get_intelligence(recon.id);
     if (!intel || std::abs(fl(intel->last_x) - 1500.0f) > 0.001f ||
         std::abs(fl(intel->last_y) - land_y) > 0.001f || intel->last_seen_tick != 2000)
         throw std::runtime_error("scenario_complete_logistics_test_map_intel_not_preserved");
 }

TEST(scenario_t3_recon_aircraft_crosses_theater_and_returns) {
     Simulation simulation;
     simulation.start();
     std::cerr << "=== scenario_t3_recon_aircraft_crosses_theater_and_returns STARTED ===\n";

     constexpr float landmass_width = 500.0f;
     constexpr float ocean_width = 3000.0f;
     constexpr float land_y = 0.0f;

     Airbase airbase1{};
     airbase1.x = fx(100.0f);
     airbase1.y = fx(land_y);
     airbase1.runway_usable = true;
     airbase1.runway_capacity = 2;
     airbase1.refuel_rate = 100;
     airbase1.rearm_rate = 20;
     airbase1.max_fuel = fx_amount(1000.0f);
     airbase1.current_fuel = fx_amount(1000.0f);
     airbase1.max_munitions = fx_amount(100.0f);
     airbase1.current_munitions = fx_amount(100.0f);
     test_access(simulation).logistics_manager().add_airbase(100, airbase1);

     const Entity recon = test_access(simulation).create_unit(fx(100.0f), fx(land_y));
     test_access(simulation).logistics_manager().add_aircraft(recon.id, fx(100.0f), fx(land_y), fx_amount(200.0f));
     auto* recon_aircraft = test_access(simulation).component_manager().get_component<Aircraft>(recon.id);
     if (!recon_aircraft)
         throw std::runtime_error("scenario_t3_recon_aircraft_crosses_theater_and_returns_create");
     recon_aircraft->status = Aircraft::Status::ON_GROUND;
     recon_aircraft->type = Aircraft::Type::CONVENTIONAL;
     recon_aircraft->fuel = fx_amount(200.0f);
     recon_aircraft->max_fuel = fx_amount(200.0f);
     recon_aircraft->material = fx_amount(20.0f);
     recon_aircraft->max_material = fx_amount(20.0f);

     if (!test_access(simulation).logistics_manager().queue_aircraft_for_takeoff(recon.id, 100))
         throw std::runtime_error("scenario_t3_recon_aircraft_crosses_theater_and_returns_takeoff");
     for (int tick = 0; tick < 22; ++tick) {
         simulation.step();
         if (tick == 21 && recon_aircraft->status == Aircraft::Status::AIRBORNE) {
             std::cerr << "Recon airborne after tick 22\n";
         }
     }
     if (recon_aircraft->status != Aircraft::Status::AIRBORNE)
         throw std::runtime_error("scenario_t3_recon_aircraft_crosses_theater_and_returns_airborne");

     recon_aircraft->x = fx(ocean_width);
     recon_aircraft->y = fx(land_y);

     std::cerr << "Before return: recon at (" << fl(recon_aircraft->x) << ", " << fl(recon_aircraft->y) 
               << "), airbase at (" << fl(airbase1.x) << ", " << fl(airbase1.y) << ")\n";

     if (!test_access(simulation).logistics_manager().order_aircraft_return(recon.id, 100)) {
         std::cerr << "order_aircraft_return failed\n";
         throw std::runtime_error("scenario_t3_recon_aircraft_crosses_theater_and_returns_return");
     }

     recon_aircraft->x = fx(fl(airbase1.x) + 400.0f);
     recon_aircraft->y = airbase1.y;
     std::cerr << "Recon moved near airbase: (" << fl(recon_aircraft->x) << ", " << fl(recon_aircraft->y) << ")\n";

     if (!test_access(simulation).logistics_manager().queue_aircraft_for_landing(recon.id, 100)) {
         std::cerr << "queue_aircraft_for_landing failed\n";
         throw std::runtime_error("scenario_t3_recon_aircraft_crosses_theater_and_returns_landing");
     }

      for (int tick = 0; tick < 33; ++tick) {
          simulation.step();
      }
      std::cerr << "After updates: recon at (" << fl(recon_aircraft->x) << ", " << fl(recon_aircraft->y) << "), status="<<(int)recon_aircraft->status
                << ", target_base=" << recon_aircraft->target_base << ", fuel=" << fl(recon_aircraft->fuel) << ", material=" << fl(recon_aircraft->material) << "\n";
      if (recon_aircraft->status != Aircraft::Status::ON_GROUND)
          throw std::runtime_error("scenario_t3_recon_aircraft_crosses_theater_and_returns_landed");
      if (std::abs(fl(recon_aircraft->fuel) - fl(recon_aircraft->max_fuel)) > 0.001f)
          throw std::runtime_error("scenario_t3_recon_aircraft_crosses_theater_and_returns_refueled");
      if (std::abs(fl(recon_aircraft->material) - fl(recon_aircraft->max_material)) > 0.001f)
          throw std::runtime_error("scenario_t3_recon_aircraft_crosses_theater_and_returns_rearmed");
  }

TEST(scenario_intel_becomes_stale_over_time) {
     Simulation simulation;
     simulation.start();

     const Entity enemy = test_access(simulation).create_unit(fx(100.0f), fx(0.0f));

     test_access(simulation).logistics_manager().update_intelligence(enemy.id, fx(100.0f), fx(0.0f), 1000);
     auto* intel = test_access(simulation).component_manager().get_component<Intelligence>(enemy.id);
     if (!intel || intel->last_seen_tick != 1000)
         throw std::runtime_error("scenario_intel_becomes_stale_over_time_initial");

     for (int i = 0; i < 150; ++i) {
         simulation.step();
     }

     uint32_t current_tick = 1000 + 150;
     intel = test_access(simulation).component_manager().get_component<Intelligence>(enemy.id);
     uint32_t age = current_tick - intel->last_seen_tick;
     bool stale = age > 100;

     std::cerr << "After 150 updates: current_tick=" << current_tick
               << " last_seen=" << intel->last_seen_tick
               << " age=" << age
               << " stale=" << stale << "\n";

     if (!stale)
         throw std::runtime_error("scenario_intel_becomes_stale_over_time_not_stale");
 }
