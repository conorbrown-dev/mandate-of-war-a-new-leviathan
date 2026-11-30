#include <cmath>

#include "test_framework.hpp"

#include "ecs/component_manager.hpp"
#include "ecs/components/carrier.hpp"
#include "ecs/components/aircraft.hpp"
#include "logistics/logistics.hpp"
#include "simulation/simulation.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"
#include "support/logistics_rig.hpp"

using namespace rts;

TEST(logistics_visibility_carrier_occupancy) {
    LogisticsRig manager;
    ComponentManager component_manager;
    manager.set_component_manager(&component_manager);
    
    int carrier_id = 1;
    float x = 100.0f;
    float y = 100.0f;
    int deck_capacity = 2;
    
    {
        Carrier carrier{};
        carrier.tier = Carrier::Tier::T1_LIGHT;
        carrier.x = fx(x);
        carrier.y = fx(y);
        carrier.runway_capacity = 1;
        carrier.refuel_rate = 100;
        carrier.rearm_rate = 20;
        carrier.max_fuel = fx_amount(5000.0f);
        carrier.current_fuel = carrier.max_fuel;
        carrier.max_munitions = fx_amount(1000.0f);
        carrier.current_munitions = carrier.max_munitions;
        carrier.runway_usable = true;
        carrier.deck_capacity = deck_capacity;
        carrier.speed = fx(0.0f);
        carrier.max_speed = fx(30.0f);
        manager.add_carrier(carrier_id, carrier);
    }
    
    if (manager.carrier_deck_occupancy(carrier_id) != 0) {
        throw std::runtime_error("carrier_occupancy_initial_should_be_zero");
    }
    
    {
        Aircraft aircraft{};
        aircraft.x = fx(x);
        aircraft.y = fx(y);
        aircraft.fuel = fx_amount(100.0f);
        aircraft.status = Aircraft::Status::AIRBORNE;
        manager.add_aircraft(1, fx(x), fx(y), fx_amount(100.0f));
    }
    
    Simulation simulation;
    simulation.start();
    if (manager.get_intelligence(1) || simulation.intelligence_age_ticks(FactionId::ELITE_PRECISION, 1) != -1 || simulation.is_intelligence_stale(FactionId::ELITE_PRECISION, 1)) {
        throw std::runtime_error("intelligence_age_before_update_should_be_minus_one");
    }
}

TEST(logistics_visibility_is_safe_return) {
    LogisticsRig manager;
    ComponentManager component_manager;
    manager.set_component_manager(&component_manager);
    
    int carrier_id = 1;
    int aircraft_id = 1;
    float x = 100.0f;
    float y = 100.0f;
    int deck_capacity = 2;
    
    {
        Carrier carrier{};
        carrier.tier = Carrier::Tier::T1_LIGHT;
        carrier.x = fx(x);
        carrier.y = fx(y);
        carrier.runway_capacity = 1;
        carrier.refuel_rate = 100;
        carrier.rearm_rate = 20;
        carrier.max_fuel = fx_amount(5000.0f);
        carrier.current_fuel = carrier.max_fuel;
        carrier.max_munitions = fx_amount(1000.0f);
        carrier.current_munitions = carrier.max_munitions;
        carrier.runway_usable = true;
        carrier.deck_capacity = deck_capacity;
        carrier.speed = fx(0.0f);
        carrier.max_speed = fx(30.0f);
        manager.add_carrier(carrier_id, carrier);
    }
    
    manager.add_aircraft(aircraft_id, fx(x), fx(y), fx_amount(50.0f));
    
    Pathfinding pathfinding(32, 32, Fixed::from_int(10));
    
    if (!manager.is_safe_return(aircraft_id, pathfinding)) {
        throw std::runtime_error("aircraft_at_carrier_should_be_safe_return");
    }
}

TEST(logistics_visibility_safe_return_uses_detour_route) {
    LogisticsRig manager;
    ComponentManager components;
    manager.set_component_manager(&components);
    Carrier carrier{};
    carrier.tier = Carrier::Tier::T1_LIGHT;
    carrier.x = fx(8.0f); carrier.y = fx(1.0f);
    carrier.runway_capacity = 1; carrier.deck_capacity = 2;
    carrier.runway_usable = true; carrier.refuel_rate = 100.0f; carrier.rearm_rate = 20.0f;
    carrier.max_fuel = carrier.current_fuel = Amount::from_int(5000);
    carrier.max_munitions = carrier.current_munitions = Amount::from_int(1000);
    manager.add_carrier(41, carrier);
    Aircraft aircraft{};
    aircraft.x = fx(1.0f); aircraft.y = fx(1.0f); aircraft.fuel = fx_amount(100.0f); aircraft.max_fuel = fx_amount(100.0f);
    aircraft.fuel_consumption_rate = fx_amount(0.5f); aircraft.material = aircraft.max_material = Amount::from_int(20);
    aircraft.material_consumption_rate = fx_amount(0.02f); aircraft.cruise_speed = fx(100.0f);
    aircraft.status = Aircraft::Status::AIRBORNE; aircraft.type = Aircraft::Type::CONVENTIONAL;
    components.add_component<Aircraft>(42, aircraft);
    Pathfinding pathfinding(16, 8);
    pathfinding.block_world_rectangle(Fixed::from_int(4), Fixed::one(), fx(0.5f), fx(0.5f));
    const auto estimate = manager.estimate_safe_return(42, pathfinding);
    if (estimate.facility_id != 41 || !estimate.distance || fl(*estimate.distance) <= std::sqrt(49.0f) + 25.0f)
        throw std::runtime_error("safe_return_did_not_use_longer_detour_route");
}

TEST(logistics_visibility_intelligence_age) {
    LogisticsRig manager;
    ComponentManager component_manager;
    manager.set_component_manager(&component_manager);
    
    int entity_id = 1;
    float x = 100.0f;
    float y = 100.0f;
    
    manager.update_intelligence(entity_id, fx(x), fx(y), 10);
    
    manager.update_intelligence(entity_id, fx(x), fx(y), 200);
    
    Intelligence* intel = manager.get_intelligence(entity_id);
    
    if (!intel) {
        throw std::runtime_error("intelligence_should_exist_after_update");
    }
    
    int age = intel->last_seen_tick;
    
    if (age < 0 || age > 200) {
        throw std::runtime_error("intelligence_age_should_be_positive_and_reasonable");
    }
}

TEST(logistics_visibility_stale_intelligence) {
    Simulation simulation;
    simulation.start();
    
    simulation.step();
    
    LogisticsRig manager = test_access(simulation).logistics_manager();
    
    int entity_id = 1;
    float x = 100.0f;
    float y = 100.0f;
    
    manager.update_intelligence(entity_id, fx(x), fx(y), simulation.simulation_tick());
    
    for (int i = 0; i < 150; ++i) {
        simulation.step();
    }
    
    Intelligence* intel = manager.get_intelligence(entity_id);
    
    if (!intel) {
        throw std::runtime_error("intelligence_should_exist");
    }
    
    int age = simulation.simulation_tick() - intel->last_seen_tick;
    
    if (age <= 100) {
        throw std::runtime_error("intelligence_150_ticks_old_should_be_stale");
    }
}

TEST(a_contact_record_ages_by_the_tick_and_is_stale_after_100) {
    Simulation simulation;
    simulation.start();
    simulation.step();
    test_access(simulation).logistics_manager().update_intelligence(7, fx(100.0f), fx(100.0f), simulation.simulation_tick());
    const auto expect = [&](int age, bool stale, const char* reason) {
        if (simulation.intelligence_age_ticks(FactionId::ELITE_PRECISION, 7) != age || simulation.is_intelligence_stale(FactionId::ELITE_PRECISION, 7) != stale) {
            throw std::runtime_error(reason);
        }
    };
    expect(0, false, "a fresh record is 0 ticks old");
    for (int tick = 0; tick < 100; ++tick) simulation.step();
    expect(100, false, "100 ticks old is not yet stale");
    simulation.step();
    expect(101, true, "101 ticks old is stale");
    test_access(simulation).logistics_manager().update_intelligence(7, fx(100.0f), fx(100.0f), simulation.simulation_tick());
    expect(0, false, "seeing it again makes it fresh");
}

TEST(logistics_visibility_takeoff_queue) {
    LogisticsRig manager;
    ComponentManager component_manager;
    manager.set_component_manager(&component_manager);
    
    int carrier_id = 1;
    float x = 100.0f;
    float y = 100.0f;
    int deck_capacity = 2;
    
    {
        Carrier carrier{};
        carrier.tier = Carrier::Tier::T1_LIGHT;
        carrier.x = fx(x);
        carrier.y = fx(y);
        carrier.runway_capacity = 1;
        carrier.refuel_rate = 100;
        carrier.rearm_rate = 20;
        carrier.max_fuel = fx_amount(5000.0f);
        carrier.current_fuel = carrier.max_fuel;
        carrier.max_munitions = fx_amount(1000.0f);
        carrier.current_munitions = carrier.max_munitions;
        carrier.runway_usable = true;
        carrier.deck_capacity = deck_capacity;
        carrier.speed = fx(0.0f);
        carrier.max_speed = fx(30.0f);
        manager.add_carrier(carrier_id, carrier);
    }
    
    if (manager.takeoff_queue_size(carrier_id) != 0) {
        throw std::runtime_error("takeoff_queue_should_be_empty_initially");
    }
}

TEST(logistics_visibility_landing_queue) {
    LogisticsRig manager;
    ComponentManager component_manager;
    manager.set_component_manager(&component_manager);
    
    int carrier_id = 1;
    float x = 100.0f;
    float y = 100.0f;
    int deck_capacity = 2;
    
    {
        Carrier carrier{};
        carrier.tier = Carrier::Tier::T1_LIGHT;
        carrier.x = fx(x);
        carrier.y = fx(y);
        carrier.runway_capacity = 1;
        carrier.refuel_rate = 100;
        carrier.rearm_rate = 20;
        carrier.max_fuel = fx_amount(5000.0f);
        carrier.current_fuel = carrier.max_fuel;
        carrier.max_munitions = fx_amount(1000.0f);
        carrier.current_munitions = carrier.max_munitions;
        carrier.runway_usable = true;
        carrier.deck_capacity = deck_capacity;
        carrier.speed = fx(0.0f);
        carrier.max_speed = fx(30.0f);
        manager.add_carrier(carrier_id, carrier);
    }
    
    if (manager.landing_queue_size(carrier_id) != 0) {
        throw std::runtime_error("landing_queue_should_be_empty_initially");
    }
}

TEST(logistics_visibility_active_runway_operations) {
    LogisticsRig manager;
    ComponentManager component_manager;
    manager.set_component_manager(&component_manager);
    
    int carrier_id = 1;
    float x = 100.0f;
    float y = 100.0f;
    int deck_capacity = 2;
    
    {
        Carrier carrier{};
        carrier.tier = Carrier::Tier::T1_LIGHT;
        carrier.x = fx(x);
        carrier.y = fx(y);
        carrier.runway_capacity = 1;
        carrier.refuel_rate = 100;
        carrier.rearm_rate = 20;
        carrier.max_fuel = fx_amount(5000.0f);
        carrier.current_fuel = carrier.max_fuel;
        carrier.max_munitions = fx_amount(1000.0f);
        carrier.current_munitions = carrier.max_munitions;
        carrier.runway_usable = true;
        carrier.deck_capacity = deck_capacity;
        carrier.speed = fx(0.0f);
        carrier.max_speed = fx(30.0f);
        manager.add_carrier(carrier_id, carrier);
    }
    
    if (manager.active_runway_operations(carrier_id) != 0) {
        throw std::runtime_error("active_runway_operations_should_be_zero_initially");
    }
}
