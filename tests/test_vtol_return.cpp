// A RETURN order sends a VTOL to the nearest friendly airfield or recovery facility, or to its
// command post when there is none. It sets down vertically. At a map airfield or the command
// post it is serviced at once; an airbase or carrier does it over time from its stores, as for a
// fighter. These run the real command path on unit data in a tiny world.
#include "test_framework.hpp"
#include "simulation/simulation.hpp"
#include "simulation/save_game.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/weapon.hpp"

#include <algorithm>
#include <string>
#include <vector>
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {
constexpr auto kFaction = FactionId::ELITE_PRECISION;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

// A flat 4 km world with the VTOL's faction command post at (-800, 0).
void build_world(Simulation& s) {
    test_access(s).configure_world_size(fx(4000.0f), fx(4000.0f));
    s.start();
    require(test_access(s).create_faction_base(kFaction, fx(-800.0f), fx(0.0f)) != INVALID_ENTITY, "command post");
}

void add_airfield(Simulation& s, float x, float y) {
    test_access(s).territorial_control().add_installation(fx(x), fx(y), InstallationType::AIRFIELD, kFaction);
}

// An airbase of the VTOL's faction with 1000 of fuel and munitions in store.
EntityId add_airbase(Simulation& s, float x, float y) {
    const Entity base = test_access(s).create_unit(fx(x), fx(y));
    test_access(s).set_unit_faction(base.id, kFaction);
    Airbase airbase{};
    airbase.x = fx(x);
    airbase.y = fx(y);
    airbase.runway_capacity = 1;
    airbase.runway_usable = true;
    airbase.refuel_rate = 20;
    airbase.rearm_rate = 10;
    airbase.max_fuel = airbase.current_fuel = fx_amount(1000.0f);
    airbase.max_munitions = airbase.current_munitions = fx_amount(1000.0f);
    test_access(s).logistics_manager().add_airbase(base.id, airbase);
    return base.id;
}

Airbase& stores(Simulation& s, EntityId base) {
    auto* airbase = test_access(s).component_manager().get_component<Airbase>(base);
    require(airbase != nullptr, "the airbase is there");
    return *airbase;
}

Aircraft& plane(Simulation& s, EntityId id) {
    auto* aircraft = test_access(s).component_manager().get_component<Aircraft>(id);
    require(aircraft != nullptr, "the aircraft is still there");
    return *aircraft;
}

// A VTOL in the air, part way through a sortie.
EntityId airborne_vtol(Simulation& s, float x, float y) {
    const int id = test_access(s).create_unit_with_type(fx(x), fx(y), UnitType::ELITE_T1_VTOL, kFaction);
    require(id >= 0, "VTOL spawns");
    const auto vtol = static_cast<EntityId>(id);
    auto& aircraft = plane(s, vtol);
    require(aircraft.type == Aircraft::Type::VTOL, "it is a VTOL");
    aircraft.status = Aircraft::Status::AIRBORNE;
    aircraft.mission = Aircraft::Mission::PATROL;
    aircraft.fuel = fx_amount(fl(aircraft.max_fuel) * 0.5f);
    aircraft.material = fx_amount(fl(aircraft.max_material) * 0.5f);
    aircraft.ammunition = fx_amount(1.0f);
    aircraft.airborne_ticks = 400;
    return vtol;
}

void order_return(Simulation& s, EntityId vtol) {
    require(s.issue_return_commands({vtol}, kFaction) == 1, "return order accepted");
}

// Steps until the VTOL has `status`, for at most `limit` ticks.
void step_until(Simulation& s, EntityId vtol, Aircraft::Status status, int limit = 600) {
    for (int tick = 0; tick < limit; ++tick) {
        s.step();
        if (plane(s, vtol).status == status) return;
    }
    require(false, "VTOL reaches status " + std::to_string(static_cast<int>(status)) +
        "; x=" + std::to_string(fl(plane(s, vtol).x)) +
        " status=" + std::to_string(static_cast<int>(plane(s, vtol).status)));
}

// Down, serviced and ready to fly.
void fly_until_landed(Simulation& s, EntityId vtol) { step_until(s, vtol, Aircraft::Status::ON_GROUND); }

void require_at(Simulation& s, EntityId vtol, float x, float y) {
    const auto& aircraft = plane(s, vtol);
    const float px = fl(s.get_unit_x(vtol)), py = fl(s.get_unit_y(vtol));
    const float ax = fl(aircraft.x), ay = fl(aircraft.y);
    require(ax == x && ay == y && px == x && py == y,
        "set down at (" + std::to_string(x) + ", " + std::to_string(y) + "); aircraft (" +
        std::to_string(ax) + ", " + std::to_string(ay) + "), position (" +
        std::to_string(px) + ", " + std::to_string(py) + ")");
}
const Carrier& carrier_stores(Simulation& s, EntityId ship) {
    const auto* carrier = test_access(s).component_manager().get_component<Carrier>(ship);
    require(carrier != nullptr, "the carrier is there");
    return *carrier;
}
} // namespace

TEST(vtol_return_order_flies_it_toward_a_friendly_airfield) {
    Simulation s;
    build_world(s);
    add_airfield(s, 0.0f, 0.0f);
    const EntityId vtol = airborne_vtol(s, 600.0f, 0.0f);
    order_return(s, vtol);
    for (int tick = 0; tick < 100; ++tick) s.step();
    require(fl(plane(s, vtol).x) < 300.0f, "flew toward the airfield; x=" + std::to_string(fl(plane(s, vtol).x)));
    require(s.get_unit_x(vtol) == plane(s, vtol).x, "the unit's position follows the aircraft");
    require(plane(s, vtol).status == Aircraft::Status::RETURNING, "still on its way");
    const auto* velocity = test_access(s).component_manager().get_component<Velocity>(vtol);
    require(velocity && fl(velocity->x) < -100.0f, "its velocity points home");
}

TEST(returning_vtol_lands_at_the_airfield_is_serviced_and_can_fly_again) {
    Simulation s;
    build_world(s);
    add_airfield(s, 0.0f, 0.0f);
    const EntityId vtol = airborne_vtol(s, 300.0f, 100.0f);
    order_return(s, vtol);
    fly_until_landed(s, vtol);
    require_at(s, vtol, 0.0f, 0.0f);
    const auto& aircraft = plane(s, vtol);
    require(aircraft.fuel == aircraft.max_fuel && aircraft.material == aircraft.max_material &&
            aircraft.ammunition == aircraft.max_ammunition && aircraft.airborne_ticks == 0,
        "refuelled and rearmed on touchdown");
    for (int tick = 0; tick < 100; ++tick) s.step();
    require_at(s, vtol, 0.0f, 0.0f);
    require(s.issue_commands({vtol}, kFaction, CommandType::MOVE, fx(200.0f), fx(0.0f)) == 1, "move accepted");
    for (int tick = 0; tick < 40; ++tick) s.step();
    require(plane(s, vtol).status == Aircraft::Status::AIRBORNE && fl(plane(s, vtol).x) > 100.0f,
        "lifts off again and flies the order");
}

TEST(returning_vtol_prefers_any_airfield_to_its_command_post) {
    Simulation s;
    build_world(s);
    add_airfield(s, 900.0f, 0.0f);
    const EntityId vtol = airborne_vtol(s, -600.0f, 0.0f);   // 200 m from the post
    order_return(s, vtol);
    fly_until_landed(s, vtol);
    require_at(s, vtol, 900.0f, 0.0f);
}

TEST(returning_vtol_without_an_airfield_lands_beside_its_command_post) {
    Simulation s;
    build_world(s);
    // An enemy airfield on the way is no use to it.
    test_access(s).territorial_control().add_installation(fx(-200.0f), fx(0.0f), InstallationType::AIRFIELD, FactionId::MASS_WARFARE);
    const EntityId vtol = airborne_vtol(s, 100.0f, 0.0f);
    order_return(s, vtol);
    fly_until_landed(s, vtol);
    require_at(s, vtol, -785.0f, 0.0f);
    require(plane(s, vtol).fuel == plane(s, vtol).max_fuel, "serviced at the command post");
}

TEST(returning_vtol_takes_the_nearer_of_an_airfield_and_a_recovery_facility) {
    Simulation s;
    build_world(s);
    add_airfield(s, 900.0f, 0.0f);
    const EntityId base = add_airbase(s, -100.0f, 0.0f);
    const EntityId vtol = airborne_vtol(s, 200.0f, 0.0f);
    order_return(s, vtol);
    fly_until_landed(s, vtol);
    require_at(s, vtol, -100.0f, 0.0f);
}

TEST(an_airbase_refuels_and_rearms_a_returned_vtol_over_time_from_its_stores) {
    Simulation s;
    build_world(s);
    const EntityId base = add_airbase(s, 0.0f, 0.0f);
    const EntityId vtol = airborne_vtol(s, 200.0f, 0.0f);
    order_return(s, vtol);
    step_until(s, vtol, Aircraft::Status::RECOVERING);
    require_at(s, vtol, 0.0f, 0.0f);
    require(test_access(s).logistics_manager().landing_queue_size(base) == 0 &&
            test_access(s).logistics_manager().active_runway_operations(base) == 0, "it used no runway");
    require(plane(s, vtol).fuel < plane(s, vtol).max_fuel, "not full on touchdown");
    require(plane(s, vtol).airborne_ticks == 0, "its airborne clock starts afresh");
    const float fuel_at_touchdown = fl(plane(s, vtol).fuel);
    const float fuel_in_store = fl(stores(s, base).current_fuel);
    const Amount munitions_in_store = stores(s, base).current_munitions;

    fly_until_landed(s, vtol);
    const auto& aircraft = plane(s, vtol);
    require(aircraft.fuel == aircraft.max_fuel && aircraft.material == aircraft.max_material &&
            aircraft.ammunition == aircraft.max_ammunition, "serviced in the end");
    const float drawn = fuel_in_store - fl(stores(s, base).current_fuel);
    const float received = fl(aircraft.max_fuel) - fuel_at_touchdown;
    require(drawn - received < 0.01f && received - drawn < 0.01f,
        "the fuel came out of the airbase's store; drawn " + std::to_string(drawn));
    require(stores(s, base).current_munitions < munitions_in_store, "so did the munitions");
}

TEST(a_vtol_at_an_airbase_without_fuel_waits_for_it) {
    Simulation s;
    build_world(s);
    const EntityId base = add_airbase(s, 0.0f, 0.0f);
    stores(s, base).current_fuel = Amount::zero();
    const EntityId vtol = airborne_vtol(s, 200.0f, 0.0f);
    order_return(s, vtol);
    step_until(s, vtol, Aircraft::Status::RECOVERING);
    for (int tick = 0; tick < 200; ++tick) s.step();
    require(plane(s, vtol).status == Aircraft::Status::RECOVERING, "still waiting for fuel");
    s.issue_commands({vtol}, kFaction, CommandType::MOVE, fx(500.0f), fx(0.0f));
    for (int tick = 0; tick < 40; ++tick) s.step();
    require_at(s, vtol, 0.0f, 0.0f);   // it cannot lift off short of fuel
    stores(s, base).current_fuel = fx_amount(1000.0f);
    fly_until_landed(s, vtol);
}

TEST(returning_vtol_goes_on_to_the_next_place_when_its_airfield_is_lost) {
    Simulation s;
    build_world(s);
    add_airfield(s, 0.0f, 0.0f);
    const EntityId vtol = airborne_vtol(s, 600.0f, 0.0f);
    order_return(s, vtol);
    for (int tick = 0; tick < 20; ++tick) s.step();
    test_access(s).territorial_control().remove_installation(fx(0.0f), fx(0.0f), InstallationType::AIRFIELD);
    fly_until_landed(s, vtol);
    require_at(s, vtol, -785.0f, 0.0f);
}

TEST(a_new_order_takes_a_vtol_off_its_way_home) {
    for (const CommandType order : {CommandType::MOVE, CommandType::STOP, CommandType::PATROL}) {
        Simulation s;
        build_world(s);
        add_airfield(s, 0.0f, 0.0f);
        const EntityId vtol = airborne_vtol(s, 600.0f, 0.0f);
        order_return(s, vtol);
        for (int tick = 0; tick < 20; ++tick) s.step();
        const float turned_at = fl(plane(s, vtol).x);
        require(turned_at < 600.0f, "it was on its way");
        const float target = order == CommandType::STOP ? 0.0f : 1200.0f;
        require(s.issue_commands({vtol}, kFaction, order, fx(target), fx(0.0f)) == 1, "new order accepted");
        for (int tick = 0; tick < 40; ++tick) s.step();
        require(plane(s, vtol).status == Aircraft::Status::AIRBORNE, "no longer returning");
        if (order == CommandType::STOP) {
            require(fl(plane(s, vtol).x) > turned_at - 20.0f, "it holds where it was stopped");
        } else {
            require(fl(plane(s, vtol).x) > turned_at + 50.0f, "it flies the new order");
        }
    }
}

TEST(attack_order_takes_a_vtol_off_its_way_home) {
    Simulation s;
    build_world(s);
    add_airfield(s, 0.0f, 0.0f);
    const EntityId vtol = airborne_vtol(s, 600.0f, 0.0f);
    const int enemy = test_access(s).create_unit_with_type(fx(500.0f), fx(0.0f), static_cast<UnitType>(13), FactionId::MASS_WARFARE);
    require(enemy >= 0, "enemy spawns");
    order_return(s, vtol);
    for (int tick = 0; tick < 10; ++tick) s.step();
    require(plane(s, vtol).status == Aircraft::Status::RETURNING, "it was on its way");
    require(s.issue_attack_commands({vtol}, kFaction, static_cast<EntityId>(enemy)) == 1, "attack accepted");
    s.step();
    require(plane(s, vtol).status == Aircraft::Status::AIRBORNE, "no longer returning");
}

TEST(returning_vtol_lands_on_a_carrier_moves_with_it_and_frees_the_deck_on_leaving) {
    Simulation s;
    build_world(s);
    const Entity ship = test_access(s).create_unit(fx(0.0f), fx(0.0f));
    test_access(s).set_unit_faction(ship.id, kFaction);
    Carrier carrier{};
    carrier.x = fx(0.0f);
    carrier.y = fx(0.0f);
    carrier.runway_capacity = 1;
    carrier.deck_capacity = 1;
    carrier.runway_usable = true;
    carrier.refuel_rate = 20;
    carrier.rearm_rate = 10;
    carrier.max_fuel = carrier.current_fuel = fx_amount(1000.0f);
    carrier.max_munitions = carrier.current_munitions = fx_amount(1000.0f);
    test_access(s).logistics_manager().add_carrier(ship.id, carrier);
    const EntityId first = airborne_vtol(s, 100.0f, 0.0f);
    const EntityId second = airborne_vtol(s, 400.0f, 0.0f);
    order_return(s, first);
    order_return(s, second);
    fly_until_landed(s, first);
    require_at(s, first, 0.0f, 0.0f);
    require(test_access(s).logistics_manager().carrier_deck_occupancy(ship.id) == 1, "it takes the deck slot");
    require(carrier_stores(s, ship.id).current_fuel < fx_amount(1000.0f), "fuelled from the ship's store");
    fly_until_landed(s, second);
    require_at(s, second, -785.0f, 0.0f);   // the deck was full

    auto* ship_position = test_access(s).component_manager().get_component<Position>(ship.id);
    ship_position->x = fx(50.0f);
    ship_position->y = fx(60.0f);
    require(test_access(s).logistics_manager().update_recovery_facility_position(ship.id, fx(50.0f), fx(60.0f)), "ship moves");
    s.step();
    require_at(s, first, 50.0f, 60.0f);

    require(s.issue_commands({first}, kFaction, CommandType::MOVE, fx(500.0f), fx(60.0f)) == 1, "move accepted");
    s.step();
    require(plane(s, first).status == Aircraft::Status::AIRBORNE, "lifts off the deck");
    require(test_access(s).logistics_manager().carrier_deck_occupancy(ship.id) == 0, "the slot is free again");
}

TEST(fire_control_leads_a_vtol_that_is_flying_home) {
    Simulation s;
    build_world(s);
    add_airfield(s, -400.0f, 0.0f);
    const EntityId vtol = airborne_vtol(s, 0.0f, 0.0f);
    order_return(s, vtol);
    s.step();
    s.step();
    const auto* velocity = test_access(s).component_manager().get_component<Velocity>(vtol);
    require(velocity && fl(velocity->x) < -100.0f, "it keeps its velocity through the movement step");
    // A gun square off its path: aimed where the target stands, the shot would have no x speed.
    const int gun = test_access(s).create_unit_with_type(plane(s, vtol).x, fx(60.0f), UnitType::ELITE_T1_VTOL,
                                            FactionId::MASS_WARFARE);
    require(gun >= 0, "shooter spawns");
    plane(s, static_cast<EntityId>(gun)).status = Aircraft::Status::AIRBORNE;
    test_access(s).component_manager().get_component<Weapon>(static_cast<EntityId>(gun))->cooldown_ticks = 0;
    auto combat = test_access(s).combat_manager();
    combat.update(test_access(s).spatial_grid(), test_access(s).component_manager());
    const auto& shots = combat.projectile_manager().projectiles();
    const auto shot = std::find_if(shots.begin(), shots.end(), [](const Projectile& p) {
        return p.active && p.faction_id == FactionId::MASS_WARFARE;
    });
    require(shot != shots.end(), "the gun fires");
    require(fl(shot->vel_x) < -20.0f, "aimed ahead of the aircraft; x speed=" + std::to_string(fl(shot->vel_x)));
}

TEST(a_match_saved_with_a_vtol_flying_home_goes_on_the_same) {
    Simulation s;
    build_world(s);
    add_airbase(s, 0.0f, 0.0f);
    const EntityId vtol = airborne_vtol(s, 600.0f, 200.0f);
    order_return(s, vtol);
    for (int tick = 0; tick < 20; ++tick) s.step();
    require(plane(s, vtol).status == Aircraft::Status::RETURNING, "saved mid-flight");
    const std::vector<uint8_t> saved = save_to_bytes(s);
    Simulation loaded;
    const std::string error = load_from_bytes(loaded, saved);
    require(error.empty(), "loads: " + error);
    for (int tick = 0; tick < 200; ++tick) {
        s.step();
        loaded.step();
        require(s.full_state_hash() == loaded.full_state_hash(), "same state at tick " + std::to_string(tick));
    }
    require(plane(loaded, vtol).status == Aircraft::Status::ON_GROUND, "both finish the flight");
}
