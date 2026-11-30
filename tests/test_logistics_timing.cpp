// What logistics decides, and on which tick: whether an aircraft can still get home (with no
// facility and with one, at the exact boundary of each of its fuel, materials and airborne time),
// what the trip is estimated to cost, how much a long flight burns, when a plane turns for home on
// its own, the ticks of a landing and servicing cycle, how long an unseen contact stays fresh, and
// which of two facilities is taken. The numbers are what the floating-point rules gave.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "edge/numbers.hpp"
#include "ecs/component_manager.hpp"
#include "logistics/logistics.hpp"
#include "mow/sim/bytes.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"
#include "support/logistics_rig.hpp"

using rts::edge::ms_of_ticks;

using namespace rts;

namespace {

void verify(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

// ---- The only places that speak the logistics types ----------------------------------------

void set_cruise(Aircraft& aircraft, float metres_per_second) { aircraft.cruise_speed = fx(metres_per_second); }
// The return time as a view shows it: milliseconds, infinite when there is no way home.
float return_ms(const Aircraft& aircraft) {
    return aircraft.predicted_return_time_ms ? fl(*aircraft.predicted_return_time_ms)
                                             : std::numeric_limits<float>::infinity();
}
float freshness_of(const Intelligence& record) { return fl(record.freshness()); }
void see(LogisticsRig& logistics, EntityId id, std::uint32_t tick) {
    logistics.update_intelligence(id, Fixed::from_int(12), Fixed::from_int(-7), tick);
}
void add_base(LogisticsRig& logistics, EntityId id, float x, float y) {
    Airbase base{};
    base.x = fx(x);
    base.y = fx(y);
    base.runway_capacity = 1;
    base.refuel_rate = 20;
    base.rearm_rate = 7;
    base.max_fuel = base.current_fuel = Amount::from_int(100000);
    base.max_munitions = base.current_munitions = Amount::from_int(100000);
    base.runway_usable = true;
    logistics.add_airbase(id, base);
}
void add_deck(LogisticsRig& logistics, EntityId id, float x, float y) {
    Carrier deck{};
    deck.x = fx(x);
    deck.y = fx(y);
    deck.runway_capacity = 1;
    deck.deck_capacity = 4;
    deck.runway_usable = true;
    logistics.add_carrier(id, deck);
}

// ---- The rules as the floating-point code had them -----------------------------------------

float old_length(float ax, float ay, float bx, float by) {
    return fl(motion::length(fx(bx) - fx(ax), fx(by) - fx(ay)));
}
struct OldReturn {
    float flight_ms;
    Amount energy, material;
};
OldReturn old_return(float ax, float ay, float bx, float by, float cruise, Amount energy_rate, Amount material_rate) {
    const float distance = old_length(ax, ay, bx, by) + 25.0f;
    const float seconds = distance / cruise;
    return {seconds * 1000.0f, mow::sim::times(energy_rate, fx(seconds)), mow::sim::times(material_rate, fx(seconds))};
}
bool old_has_time(std::uint32_t airborne, std::uint32_t most, float flight_ms) {
    return most == 0 || ms_of_ticks(airborne) + flight_ms <= ms_of_ticks(most);
}

// One aircraft, and one airfield at the origin if asked.
struct Yard {
    ComponentManager components;
    LogisticsRig logistics;
    Pathfinding pathfinding{320, 320, Fixed::one(), Fixed::from_int(-160), Fixed::from_int(-160)};
    static constexpr EntityId kPlane = 7, kBase = 3;
    Yard(float x, float y, float cruise, bool with_base) {
        logistics.set_component_manager(&components);
        if (with_base) add_base(logistics, kBase, 0.0f, 0.0f);
        Aircraft aircraft{};
        aircraft.x = fx(x);
        aircraft.y = fx(y);
        set_cruise(aircraft, cruise);
        aircraft.status = Aircraft::Status::AIRBORNE;
        aircraft.type = Aircraft::Type::CONVENTIONAL;
        aircraft.fuel = aircraft.max_fuel = Amount::from_int(1000000);
        aircraft.material = aircraft.max_material = Amount::from_int(1000000);
        aircraft.fuel_consumption_rate = fx_amount(0.5f);
        aircraft.material_consumption_rate = fx_amount(0.02f);
        aircraft.target_base = INVALID_ENTITY;
        components.add_component(kPlane, aircraft);
    }
    Aircraft& plane() { return *components.get_component<Aircraft>(kPlane); }
    SafeReturnEstimate estimate() { return logistics.estimate_safe_return(kPlane, pathfinding); }
};

struct Trail {
    std::uint64_t hash = 1469598103934665603ull;
    void add(std::uint64_t value) {
        for (int byte = 0; byte < 8; ++byte) {
            hash ^= (value >> (8 * byte)) & 0xFFu;
            hash *= 1099511628211ull;
        }
    }
};

}  // namespace

TEST(with_no_facility_a_conventional_aircraft_has_no_way_home) {
    Yard yard(100.0f, 20.0f, 140.0f, false);
    const SafeReturnEstimate estimate = yard.estimate();
    verify(estimate.facility_id == INVALID_ENTITY && !estimate.safe, "no facility, not safe");
    verify(estimate.energy_cost == Amount::max() && estimate.material_cost == Amount::max(), "and no price on getting home");
    verify(!yard.plane().safe_return && yard.plane().closest_recovery_facility == INVALID_ENTITY, "the plane is told");
    verify(yard.plane().predicted_return_energy == Amount::max() && std::isinf(return_ms(yard.plane())), "with no time shown");
    // A second look, from the cache, says the same; so does a plane with nothing to burn.
    verify(!yard.estimate().safe, "still not safe");
    yard.plane().fuel_consumption_rate = Amount::zero();
    yard.plane().material_consumption_rate = Amount::zero();
    verify(!yard.estimate().safe && std::isinf(return_ms(yard.plane())), "a free flight home needs somewhere to go");
    // A VTOL needs no facility: it is safe while it has fuel, materials and airborne time.
    Yard vtol(100.0f, 20.0f, 105.0f, false);
    vtol.plane().type = Aircraft::Type::VTOL;
    vtol.plane().max_airborne_ticks = 100;
    vtol.plane().airborne_ticks = 99;
    verify(vtol.estimate().safe && vtol.estimate().energy_cost == Amount::zero() && return_ms(vtol.plane()) == 0.0f, "a VTOL");
    vtol.plane().airborne_ticks = 100;
    verify(!vtol.estimate().safe, "out of time");
    vtol.plane().airborne_ticks = 0;
    vtol.plane().material = Amount::zero();
    verify(!vtol.estimate().safe, "out of materials");
    vtol.plane().material_consumption_rate = Amount::zero();
    verify(vtol.estimate().safe, "which it does not then need");
    vtol.plane().fuel = Amount::zero();
    verify(!vtol.estimate().safe, "out of fuel");
}

// "No way home" and "this answer holds anywhere" are saved as such: the caches read back answer as
// the ones written did, and the bytes are the same again.
TEST(the_saved_caches_keep_an_answer_that_is_missing) {
    for (const bool with_base : {false, true}) {
        Yard written(100.0f, 20.0f, 140.0f, with_base);
        written.estimate();
        mow::sim::ByteWriter out;
        written.logistics.write(out);
        Yard read(100.0f, 20.0f, 140.0f, with_base);
        mow::sim::ByteReader in(out.data());
        LogisticsTables tables;
        verify(read.logistics.read(in, tables) && in.remaining() == 0, "the state reads back");
        read.logistics.place_tables(std::move(tables));
        mow::sim::ByteWriter again;
        read.logistics.write(again);
        verify(again.data() == out.data(), "to the same bytes");
        const SafeReturnEstimate estimate = read.estimate();
        // (With nowhere to go home to there is nothing to check a kept answer against, so it is worked
        // out again.)
        verify(read.logistics.safe_return_cache_hits() == (with_base ? 1u : 0u), "the cache answers as the one written would");
        verify(estimate.distance.has_value() == with_base && estimate.flight_time_ms.has_value() == with_base &&
               estimate.safe == with_base, "and is as it was");
        // A lookup with one candidate, or none, holds however far the next question is asked from.
        read.logistics.find_nearest_recovery_facility(fx(1.0f), fx(1.0f), RecoveryFacility::Type::AIRBASE);
        const std::size_t hits = read.logistics.facility_lookup_cache_hits();
        read.logistics.find_nearest_recovery_facility(fx(120.0f), fx(100.0f), RecoveryFacility::Type::AIRBASE);
        verify(read.logistics.facility_lookup_cache_hits() == hits + 1, "anywhere in the same cell");
    }
}

TEST(with_one_facility_the_return_is_safe_up_to_the_same_millionth_of_fuel_and_materials) {
    const float cruises[] = {90.0f, 105.0f, 140.0f, 160.0f, 100.0f};
    int checked = 0;
    for (int step = 0; step < 400; ++step) {
        const float cruise = cruises[step % 5];
        const float x = 3.7f + 0.37f * static_cast<float>(step), y = -2.1f + 0.23f * static_cast<float>(step % 37);
        Yard yard(x, y, cruise, true);
        const OldReturn old = old_return(x, y, 0.0f, 0.0f, cruise, fx_amount(0.5f), fx_amount(0.02f));
        yard.plane().fuel = old.energy;
        yard.plane().material = old.material;
        SafeReturnEstimate estimate = yard.estimate();
        verify(estimate.facility_id == Yard::kBase && estimate.safe, "exactly enough is enough, step " + std::to_string(step));
        verify(estimate.energy_cost == old.energy && estimate.material_cost == old.material,
               "the price is the old one, step " + std::to_string(step));
        verify(return_ms(yard.plane()) == old.flight_ms, "and so is the time shown, step " + std::to_string(step) + ": " +
               std::to_string(return_ms(yard.plane())) + " for " + std::to_string(old.flight_ms));
        yard.plane().fuel = old.energy - Amount::from_raw(1);
        verify(!yard.estimate().safe, "a millionth less fuel is not");
        yard.plane().fuel = old.energy;
        yard.plane().material = old.material - Amount::from_raw(1);
        verify(!yard.estimate().safe, "nor a millionth less materials");
        ++checked;
    }
    verify(checked == 400, "the sweep ran");
}

TEST(with_one_facility_the_return_is_safe_up_to_the_same_tick_of_airborne_time) {
    int checked = 0, apart = 0;
    for (const float cruise : {90.0f, 100.0f, 140.0f, 160.0f}) {
        // Distances whose flight is a whole number of ticks (with the 25 m reserve), a hair past, and between.
        for (int k = 8; k <= 2600; k += 13) {
            const float whole = cruise * 0.05f * static_cast<float>(k) - 25.0f;
            if (whole <= 1.0f) continue;
            for (const float distance : {whole, std::nextafter(whole, 1.0e9f), whole + 1.1f}) {
                const OldReturn old = old_return(distance, 0.0f, 0.0f, 0.0f, cruise, fx_amount(0.5f), fx_amount(0.02f));
                const auto about = static_cast<std::uint32_t>(old.flight_ms / 50.0f);
                Yard yard(distance, 0.0f, cruise, true);
                // Long-serving airframes too, where the milliseconds in use no longer hold the fraction.
                for (const std::uint32_t airborne : {0u, 1234u, 299999u, 2000001u}) {
                    for (std::uint32_t spare = about > 1 ? about - 1 : 0; spare <= about + 2; ++spare) {
                        if (airborne + spare == 0) continue;
                        yard.plane().airborne_ticks = airborne;
                        yard.plane().max_airborne_ticks = airborne + spare;
                        const bool safe = yard.estimate().safe;
                        const bool expected = old_has_time(airborne, airborne + spare, old.flight_ms);
                        verify(safe == expected, "cruise " + std::to_string(cruise) + ", " + std::to_string(distance) + " m, " +
                               std::to_string(airborne) + " airborne, " + std::to_string(spare) + " to spare: " +
                               (safe ? "safe" : "not safe") + " but the float rule says otherwise");
                        const bool exact = static_cast<double>(spare) * 50.0 >= static_cast<double>(old.flight_ms);
                        apart += expected != exact ? 1 : 0;
                        ++checked;
                    }
                }
                // No limit: always time enough.
                yard.plane().airborne_ticks = 4000000;
                yard.plane().max_airborne_ticks = 0;
                verify(yard.estimate().safe, "no airborne limit");
            }
        }
    }
    std::cout << "    (" << checked << " time boundaries, " << apart << " of them off exact arithmetic)\n";
    verify(checked > 20000 && apart > 0, "the sweep includes cases where float rounding decides");
}

TEST(a_long_flight_burns_the_same_totals_and_ends_on_the_same_tick) {
    std::string got;
    const struct {
        const char* fuel_rate;
        float fuel, fuel_per_second, material, material_per_second;
        std::uint32_t most;
    } flights[] = {{"fighter", 400.0f, 0.35f, 20.0f, 0.02f, 0}, {"vtol", 250.0f, 0.5f, 10.0f, 0.0f, 0},
                   {"timed", 1000.0f, 0.001f, 5.0f, 0.001f, 6000}, {"fine", 100.0f, 0.333333f, 100.0f, 0.016667f, 0}};
    for (const auto& flight : flights) {
        Yard yard(50.0f, 0.0f, 100.0f, true);
        Aircraft& plane = yard.plane();
        plane.fuel = fx_amount(flight.fuel);
        plane.fuel_consumption_rate = fx_amount(flight.fuel_per_second);
        plane.material = fx_amount(flight.material);
        plane.material_consumption_rate = fx_amount(flight.material_per_second);
        plane.max_airborne_ticks = flight.most;
        std::uint32_t ticks = 0;
        Amount fuel_at_3000, material_at_3000;
        while (yard.plane().status != Aircraft::Status::CRASHED && ticks < 100000) {
            yard.logistics.update_all();
            ++ticks;
            if (ticks == 3000) {
                fuel_at_3000 = yard.plane().fuel;
                material_at_3000 = yard.plane().material;
            }
        }
        got += std::string(flight.fuel_rate) + " " + std::to_string(ticks) + " " + std::to_string(fuel_at_3000.raw()) + " " +
               std::to_string(material_at_3000.raw()) + " " + std::to_string(yard.plane().fuel.raw()) + " " +
               std::to_string(yard.plane().material.raw()) + "; ";
    }
    ComponentManager components;
    LogisticsRig logistics;
    logistics.set_component_manager(&components);
    NavalVessel boat{};
    boat.fuel = boat.max_fuel = Amount::from_int(500);
    boat.fuel_consumption_rate = fx_amount(0.12345f);
    components.add_component<NavalVessel>(9, boat);
    std::uint32_t ticks = 0;
    while (!components.get_component<NavalVessel>(9)->is_stranded && ticks < 200000) {
        logistics.update_all();
        ++ticks;
        if (ticks == 40000) got += "boat at 40000 " + std::to_string(components.get_component<NavalVessel>(9)->fuel.raw()) + " ";
    }
    got += "stranded " + std::to_string(ticks);
    verify(got == "fighter 20000 347500000 17000000 50000000 0; vtol 10000 175000000 10000000 0 10000000; timed 6000 999850000 4850000 999700000 4700000; fine 6000 49999000 97501000 0 95002000; boat at 40000 253080000 stranded 80998", got);
}

TEST(an_unseen_contact_stays_fresh_for_the_same_ticks) {
    ComponentManager components;
    LogisticsRig logistics;
    logistics.set_component_manager(&components);
    see(logistics, 5, 1);
    logistics.update_all();
    verify(freshness_of(*logistics.get_intelligence(5)) == 1.0f, "a contact in sight does not fade");
    logistics.archive_intelligence(5);
    std::uint32_t ticks = 0;
    while (freshness_of(*logistics.get_intelligence(5)) > 0.0f && ticks < 1000) {
        logistics.update_all();
        ++ticks;
        const float shown = freshness_of(*logistics.get_intelligence(5));
        const float nominal = std::max(0.0f, 1.0f - 0.005f * static_cast<float>(ticks));
        verify(std::abs(shown - nominal) < 0.00001f, "it fades a two-hundredth a tick, at tick " + std::to_string(ticks));
    }
    // One tick more than the nominal two hundred, as the float countdown went.
    verify(ticks == 201, "gone after " + std::to_string(ticks) + " ticks");
    logistics.update_all();
    verify(freshness_of(*logistics.get_intelligence(5)) == 0.0f, "and stays gone");
}

// A sighting's confidence is saved and hashed, and the reader refuses a value it does not know, so
// a new record must not be left with whatever was in memory. The record is made in memory that was
// filled first, so that a member nobody sets shows.
TEST(a_new_sighting_has_a_set_confidence) {
    alignas(Intelligence) unsigned char storage[sizeof(Intelligence)];
    std::memset(storage, 0xA5, sizeof(storage));
    const Intelligence* made = new (storage) Intelligence;
    verify(made->confidence == Intelligence::Confidence::HIGH,
           "a new record has confidence " + std::to_string(static_cast<int>(made->confidence)));
    ComponentManager components;
    LogisticsRig logistics;
    logistics.set_component_manager(&components);
    see(logistics, 5, 1);
    verify(logistics.get_intelligence(5)->confidence == Intelligence::Confidence::HIGH, "and so has a sighting");
}

TEST(a_plane_turns_for_home_on_the_same_tick) {
    // A fighter ordered nowhere, near or far from its side's airfield, short of fuel, materials or
    // airborne hours. The tick is the one its way home begins.
    const struct {
        float x, y, fuel, material;
        std::uint32_t airborne_left;   // 0: no limit
    } starts[] = {{2000.0f, 0.0f, 40.0f, 1000.0f, 0},   {-3500.0f, 1500.0f, 45.0f, 1000.0f, 0},
                  {9000.0f, -7000.0f, 80.0f, 1000.0f, 0}, {500.5f, 250.25f, 33.3f, 1000.0f, 0},
                  {2000.0f, 0.0f, 1000.0f, 3.0f, 0},     {-6000.0f, -2000.0f, 1000.0f, 4.7f, 0},
                  {2000.0f, 0.0f, 1000.0f, 1000.0f, 2600}, {7777.7f, 3333.3f, 1000.0f, 1000.0f, 4000},
                  {0.0f, 100.0f, 1000.0f, 1000.0f, 1900}};
    std::string got;
    for (const auto& start : starts) {
        Simulation simulation;
        test_access(simulation).configure_world_size(fx(40000.0f), fx(40000.0f));
        simulation.start();
        test_access(simulation).enable_ai(false);
        const FactionId elite = FactionId::ELITE_PRECISION;
        test_access(simulation).create_faction_base(elite, fx(-15000.0f), fx(-15000.0f));
        test_access(simulation).territorial_control_manager().add_installation(fx(0.0f), fx(0.0f), InstallationType::AIRFIELD, elite);
        const int id = test_access(simulation).create_unit_with_type(fx(start.x), fx(start.y), UnitType::ELITE_T1_FIGHTER, elite);
        verify(id >= 0, "a fighter");
        Aircraft& plane = *test_access(simulation).component_manager().get_component<Aircraft>(static_cast<EntityId>(id));
        plane.status = Aircraft::Status::AIRBORNE;
        plane.mission = Aircraft::Mission::PATROL;
        plane.fuel = fx_amount(start.fuel);
        plane.fuel_consumption_rate = fx_amount(0.37f);
        plane.material = fx_amount(start.material);
        plane.material_consumption_rate = fx_amount(0.021f);
        plane.airborne_ticks = 0;
        plane.max_airborne_ticks = start.airborne_left;
        int ticks = 0;
        while (!test_access(simulation).component_manager().get_component<FerryFlight>(static_cast<EntityId>(id)) && ticks < 20 * 600 &&
               test_access(simulation).component_manager().get_component<Aircraft>(static_cast<EntityId>(id))) {
            simulation.step();
            ++ticks;
        }
        got += std::to_string(ticks) + " ";
        simulation.stop();
    }
    verify(got == "98 195 706 51 823 1843 708 804 138 ", got);
}

TEST(a_return_lands_and_is_serviced_on_the_same_ticks) {
    std::string got;
    std::vector<std::pair<float, float>> starts = {{620.0f, 0.0f}, {420.0f, 560.0f}, {-700.3f, 311.7f}, {353.6f, -353.6f},
                                                   {900.0f, 1200.0f}, {300.0f, 400.1f}};
    // Along a 3-4-5 line, whole ticks of flight (7 m at 140 m/s) outside the 500 m circle: the
    // plane comes to rest exactly on it, where the float rounding of the steps decides the tick.
    for (int k = 1; k <= 12; ++k) {
        const float away = 500.0f + 7.0f * static_cast<float>(k);
        starts.push_back({away * 0.6f, away * 0.8f});
    }
    for (const auto& start : starts) {
        Simulation simulation;
        test_access(simulation).configure_world_size(fx(4000.0f), fx(4000.0f));
        simulation.start();
        test_access(simulation).enable_ai(false);
        const EntityId field = test_access(simulation).create_faction_base(FactionId::ELITE_PRECISION, fx(0.0f), fx(0.0f));
        LogisticsRig bases = test_access(simulation).logistics_manager();
        add_base(bases, field, 0.0f, 0.0f);
        const int id = test_access(simulation).create_unit_with_type(fx(start.first), fx(start.second), UnitType::ELITE_T1_FIGHTER,
                                                        FactionId::ELITE_PRECISION);
        verify(id >= 0, "a fighter");
        const auto plane_id = static_cast<EntityId>(id);
        {
            Aircraft& plane = *test_access(simulation).component_manager().get_component<Aircraft>(plane_id);
            plane.status = Aircraft::Status::RETURNING;
            plane.mission = Aircraft::Mission::REFUEL;
            plane.target_base = field;
            plane.fuel = plane.max_fuel - Amount::from_int(11);
        }
        Aircraft::Status last = Aircraft::Status::RETURNING;
        for (int tick = 1; tick <= 2000; ++tick) {
            simulation.step();
            const Aircraft* plane = test_access(simulation).component_manager().get_component<Aircraft>(plane_id);
            if (!plane) {
                got += "lost@" + std::to_string(tick);
                break;
            }
            if (plane->status != last) {
                last = plane->status;
                got += std::to_string(static_cast<int>(last)) + "@" + std::to_string(tick) + " ";
            }
            if (last == Aircraft::Status::ON_GROUND) break;
        }
        got += "; ";
        simulation.stop();
    }
    verify(got == "6@18 7@38 0@50 ; 6@29 7@49 0@62 ; 6@39 7@59 0@72 ; 6@1 7@21 0@33 ; 6@143 7@163 0@179 ; 6@1 7@21 0@33 ; 6@1 7@21 0@33 ; 6@2 7@22 0@34 ; 6@3 7@23 0@35 ; 6@4 7@24 0@36 ; 6@5 7@25 0@37 ; 6@6 7@26 0@38 ; 6@7 7@27 0@39 ; 6@8 7@28 0@40 ; 6@9 7@29 0@41 ; 6@10 7@30 0@42 ; 6@11 7@31 0@43 ; 6@12 7@32 0@44 ; ", got);
}

// A ferried or returning aircraft is serviced when it has rolled to rest, and is parked when it
// has taxied to its apron slot; both end on a tick. Airfields far from the middle of the map take
// eight new fighters each; then two parked ones are sent out and turn for home when they run low.
// For every landing: "plane:rest-tick/parked-tick/slot". The third airfield is 28 km out, where
// single precision holds places 2 mm apart: the taxi, which chooses its end of the apron from the
// heading of each step, only works while its route and the touchdown point are rounded alike.
TEST(ferried_and_returning_aircraft_come_to_rest_and_park_on_the_same_ticks) {
    const auto at = [](double metres) { return Fixed::from_raw(static_cast<std::int64_t>(metres * 65536.0)); };
    struct Field { double world, base_x, base_y, field_x, field_y; };
    std::string got;
    for (const Field& place : {Field{40000, -9000.37, 12000.81, -8345.67, 13210.43},
                              Field{40000, -11000.55, -9000.12, -9876.54, -8765.43},
                              Field{64000, -29200.31, 28100.52, -28601.193, 28410.431}}) {
        Simulation simulation;
        test_access(simulation).enable_ai(false);
        test_access(simulation).configure_world_size(at(place.world), at(place.world));
        simulation.start();
        verify(test_access(simulation).create_faction_base(FactionId::ELITE_PRECISION, at(place.base_x), at(place.base_y)) != INVALID_ENTITY, "a base");
        test_access(simulation).territorial_control().add_installation(at(place.field_x), at(place.field_y), InstallationType::AIRFIELD,
                                                          FactionId::ELITE_PRECISION);
        const Amount plenty = Amount::from_int(1000000);
        std::map<EntityId, std::pair<int, bool>> rest;   // the tick it came to rest, and whether it is parked
        std::vector<EntityId> parked;
        int sent = 0;
        for (int tick = 1; tick <= 14000; ++tick) {
            test_access(simulation).set_reinforcement_resources(FactionId::ELITE_PRECISION, plenty, plenty);
            if (tick % 650 == 3 && tick < 650 * 8) {
                simulation.issue_queue_unit_command(FactionId::ELITE_PRECISION, UnitType::ELITE_T1_FIGHTER,
                                                    at(place.field_x + 211.3), at(place.field_y - 97.9));
            }
            if ((tick == 9000 || tick == 9040) && parked.size() > 4) {
                const EntityId plane = parked[sent == 0 ? 1 : 4];
                ++sent;
                test_access(simulation).move_unit(plane, at(place.field_x + 3100.4 * sent), at(place.field_y - 2250.7));
            }
            if (tick == 9600) {
                for (const std::size_t index : {std::size_t{1}, std::size_t{4}}) {
                    if (index >= parked.size()) continue;
                    if (Aircraft* plane = test_access(simulation).component_manager().get_component<Aircraft>(parked[index])) {
                        plane->fuel = Amount::from_int(60);
                    }
                }
            }
            simulation.step();
            for (const EntityId id : test_access(simulation).component_manager().view<FerryFlight>()) {
                const FerryFlight& flight = *test_access(simulation).component_manager().get_component<FerryFlight>(id);
                auto found = rest.find(id);
                if (flight.taxiing && (found == rest.end() || found->second.second)) rest[id] = {tick, false};
                found = rest.find(id);
                if (flight.landed && found != rest.end() && !found->second.second) {
                    found->second.second = true;
                    got += std::to_string(id) + ":" + std::to_string(found->second.first) + "/" + std::to_string(tick) + "/" +
                           std::to_string(flight.parking_slot) + " ";
                    parked.push_back(id);
                }
            }
        }
        got += "; ";
    }
    verify(got == "2:2986/4450/0 3:3636/5170/1 4:4286/5890/2 5:4936/6610/3 6:5586/7330/4 7:6236/8050/5 8:6886/8770/6 9:7536/9068/7 3:11039/13870/1 ; 2:2741/5502/0 3:3391/6222/1 4:4041/6942/2 5:4691/7662/3 6:5341/8382/4 7:5991/9102/5 8:6641/9822/6 9:7291/10120/7 3:11039/13870/1 ; 2:1727/3191/0 3:2377/3911/1 4:3027/4631/2 5:3677/5351/3 6:4327/6071/4 7:4977/6791/5 8:5627/7511/6 9:6277/7809/7 3:11039/13874/1 ; ", got);
}

TEST(the_saved_return_and_lookup_caches_answer_on_the_same_ticks) {
    // A plane flying past two airfields, straight, aslant and in short hops: which looks the caches
    // answered and which were worked out again.
    std::string got;
    const float steps[][2] = {{5.0f, 0.0f}, {3.0f, 4.0f}, {3.1f, -4.3f}, {0.7f, 0.2f}, {-12.5f, 0.0f}, {24.99f, 0.0f}};
    for (const auto& step : steps) {
        Yard yard(40.3f, -11.7f, 140.0f, true);
        add_base(yard.logistics, 4, 301.0f, 77.0f);
        Trail trail;
        // The steps are added up in floats and each place is then what an aircraft can hold, to
        // the nearest 1/65536. (Before positions were Fixed the plane kept the float's finer bits
        // this near the middle, and the first two flights, whose steps come to exactly the 25 m an
        // estimate is reused over, missed once or twice more. The float build fed these rounded
        // places gives the figures below.)
        float px = 40.3f, py = -11.7f;
        for (int tick = 0; tick < 120; ++tick) {
            px += step[0];
            py += step[1];
            yard.plane().x = fx(px);
            yard.plane().y = fx(py);
            const SafeReturnEstimate estimate = yard.estimate();
            trail.add(estimate.facility_id);
            trail.add(static_cast<std::uint64_t>(estimate.energy_cost.raw()));
            trail.add(yard.logistics.safe_return_cache_hits());
            trail.add(yard.logistics.facility_lookup_cache_hits());
        }
        got += std::to_string(yard.logistics.safe_return_cache_hits()) + "/" +
               std::to_string(yard.logistics.facility_lookup_cache_hits()) + "/" + std::to_string(trail.hash) + " ";
    }
    verify(got == "100/27/550344863714024159 100/21/8280284841791149335 96/23/7838795512958568373 116/4/10352749997060731243 79/56/10332973557335058726 60/70/5325276202927180595 ", got);
}

TEST(of_two_facilities_as_near_the_lower_id_is_taken_and_a_base_before_a_deck) {
    ComponentManager components;
    LogisticsRig logistics;
    logistics.set_component_manager(&components);
    add_base(logistics, 12, 100.0f, 0.0f);
    add_base(logistics, 11, -100.0f, 0.0f);
    verify(logistics.find_nearest_recovery_facility(fx(0.0f), fx(0.0f), RecoveryFacility::Type::AIRBASE) == 11, "as near: the lower id");
    verify(logistics.find_nearest_recovery_facility(fx(0.5f), fx(0.0f), RecoveryFacility::Type::AIRBASE) == 12, "nearer by half a metre");
    verify(logistics.find_nearest_recovery_facility(fx(-0.5f), fx(300.0f), RecoveryFacility::Type::AIRBASE) == 11, "and the other way");
    add_deck(logistics, 2, 0.0f, 100.0f);
    verify(logistics.find_nearest_aircraft_recovery_facility(fx(0.0f), fx(0.0f)) == 11, "a base before a deck as near");
    verify(logistics.find_nearest_aircraft_recovery_facility(fx(0.0f), fx(1.0f)) == 2, "but not before a nearer deck");
    verify(logistics.find_nearest_recovery_facility(fx(0.0f), fx(0.0f), RecoveryFacility::Type::NAVAL_BASE) == INVALID_ENTITY, "no harbour");
    logistics.add_naval_base(11, Fixed::from_int(-100), Fixed::zero(), Fixed::from_int(80));
    verify(logistics.find_nearest_recovery_facility(fx(5000.0f), fx(0.0f), RecoveryFacility::Type::NAVAL_BASE) == 11, "now one");
}
