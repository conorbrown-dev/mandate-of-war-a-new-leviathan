// The ticks on which fuel arrives and sites change hands: the shipment's estimate when it is
// ordered and on every tick of its way, the tick it is delivered, and the tick a unit takes a fuel
// depot or a Materials site. The numbers are what the floating-point rules gave; the user chose to
// keep every finishing tick. (Fuel is only ever shipped in or taken: nothing here is extracted.)

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "edge/numbers.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using rts::edge::ticks_covering;

using namespace rts;

namespace {

void verify(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

constexpr FactionId kElite = FactionId::ELITE_PRECISION;

// ---- The only places that speak the shipment's own number types ----------------------------

std::uint32_t eta_total(const FuelShipment& shipment) { return shipment.total_ticks; }
std::uint32_t eta_left(const FuelShipment& shipment) { return shipment.remaining_ticks; }

// ---- The rules as the floating-point code had them -----------------------------------------

float old_length(float ax, float ay, float bx, float by) {
    return fl(motion::length(fx(bx) - fx(ax), fx(by) - fx(ay)));
}
// The fewest whole ticks lasting the estimate the old code kept in milliseconds.
std::uint32_t old_flight_total(float field_x, float entry_x) {
    return ticks_covering(std::max(0.0f, field_x - entry_x - 200.0f) / 90.0f * 1000.0f);
}
std::uint32_t old_flight_left(float distance) { return ticks_covering(std::max(0.0f, distance - 200.0f) / 90.0f * 1000.0f); }
std::uint32_t old_voyage_total(float lane) { return ticks_covering(lane / 22.0f * 1000.0f); }
std::uint32_t old_voyage_left(float distance) { return ticks_covering(std::max(0.0f, distance - 80.0f) / 22.0f * 1000.0f); }

struct Trail {
    std::uint64_t hash = 1469598103934665603ull;
    void add(std::uint64_t value) {
        for (int byte = 0; byte < 8; ++byte) {
            hash ^= (value >> (8 * byte)) & 0xFFu;
            hash *= 1099511628211ull;
        }
    }
};

struct Theater {
    Simulation simulation;
    explicit Theater(float size) { test_access(simulation).configure_world_size(fx(size), fx(size)); }
    ~Theater() { simulation.stop(); }
    EntityId renew() {
        simulation.reset();
        test_access(simulation).enable_ai(false);
        const EntityId post = test_access(simulation).create_faction_base(kElite, fx(-1200.0f), fx(-1300.0f));
        verify(post != INVALID_ENTITY, "a command post");
        test_access(simulation).set_reinforcement_resources(kElite, Amount::from_int(100000), Amount::zero());
        return post;
    }
    float entry_x() {
        return fl(test_access(simulation).pathfinding().west_centre()) - fl(test_access(simulation).pathfinding().cell_extent());
    }
    void airfield(float x, float y) {
        test_access(simulation).territorial_control_manager().add_installation(fx(x), fx(y), InstallationType::AIRFIELD, kElite);
    }
    void port(float entry_y) {
        verify(test_access(simulation).add_port(1, Fixed::from_int(-620), Fixed::zero(), Fixed::from_int(-600), Fixed::zero(),
                   Fixed::from_int(-600), fx(entry_y), static_cast<int>(kElite)), "a port");
    }
    float fuel(EntityId post) { return fl(test_access(simulation).production_manager().tactical_resources(post)->fuel.current); }
};

}  // namespace

TEST(a_fuel_shipment_is_first_estimated_at_the_same_ticks) {
    Theater air(40000.0f);
    air.renew();
    const float entry = air.entry_x();
    // Airfields a whole number of ticks of flight from the edge (4.5 m each), a hair past it, and between.
    int checked = 0, past_whole = 0;
    for (int n = 60; n <= 8800; n += 29) {
        const float whole = entry + 200.0f + 4.5f * static_cast<float>(n);
        for (const float x : {whole, std::nextafter(whole, 1.0e9f), whole + 0.7f}) {
            air.renew();
            air.airfield(x, 100.0f);
            const bool flown = test_access(air.simulation).request_fuel_shipment(kElite);
            verify(flown, "ordered by air: " + air.simulation.fuel_supply_reason(kElite));
            const FuelShipment& shipment = *air.simulation.fuel_shipment(kElite);
            const float field = fl(fx(x));
            const std::uint32_t old = old_flight_total(field, entry);
            verify(eta_total(shipment) == old && eta_left(shipment) == old,
                   "flight to " + std::to_string(x) + ": " + std::to_string(eta_total(shipment)) + " for " + std::to_string(old));
            past_whole += old != static_cast<std::uint32_t>(n) ? 1 : 0;
            ++checked;
        }
    }
    verify(checked > 900 && past_whole > 0, "the sweep ran");
    Theater sea(4000.0f);
    int voyages = 0;
    std::vector<float> lanes = {6000.0f, 6500.0f, 12345.678f, 90.5f};
    for (int step = 100; step <= 12000; step += 37) {
        lanes.push_back(1.1f * static_cast<float>(step));
        lanes.push_back(std::nextafter(1.1f * static_cast<float>(step), 1.0e9f));
    }
    for (const float lane : lanes) {
        sea.renew();
        sea.port(lane);
        const bool sailed = test_access(sea.simulation).request_sea_fuel_shipment(kElite);
        verify(sailed, "ordered by sea, lane " + std::to_string(lane) + ": " + sea.simulation.fuel_supply_reason(kElite));
        const FuelShipment& shipment = *sea.simulation.fuel_shipment(kElite);
        const float measured = old_length(-600.0f, fl(fx(lane)), -600.0f, 0.0f);
        verify(eta_total(shipment) == old_voyage_total(measured) && eta_left(shipment) == eta_total(shipment),
               "voyage of " + std::to_string(lane) + ": " + std::to_string(eta_total(shipment)) + " for " +
               std::to_string(old_voyage_total(measured)));
        ++voyages;
    }
    verify(voyages > 600, "the voyages ran");
}

namespace {
// Runs a shipment to its end, checking every tick's estimate against the old rule.
std::string run_shipment(Theater& theater, EntityId post, float destination_x, float destination_y,
                         std::uint32_t (*old_left)(float)) {
    Simulation& simulation = theater.simulation;
    const std::uint32_t ordered = simulation.simulation_tick();
    const std::uint32_t total = eta_total(*simulation.fuel_shipment(kElite));
    Trail trail;
    for (int tick = 0; tick < 20 * 600 && simulation.fuel_shipment(kElite); ++tick) {
        simulation.step();
        const FuelShipment* shipment = simulation.fuel_shipment(kElite);
        if (!shipment) break;
        verify(eta_total(*shipment) == total, "the whole trip's estimate does not change");
        const Position& at = *test_access(simulation).component_manager().get_component<Position>(shipment->transport);
        const std::uint32_t old = old_left(old_length(fl(at.x), fl(at.y), destination_x, destination_y));
        verify(eta_left(*shipment) == old, "on tick " + std::to_string(tick) + " the estimate is " +
               std::to_string(eta_left(*shipment)) + " for " + std::to_string(old));
        trail.add(eta_left(*shipment));
    }
    verify(theater.fuel(post) == fl(balance_rules().fuel.shipment_load), "the fuel arrives: " + simulation.fuel_supply_reason(kElite));
    return "total " + std::to_string(total) + ", delivered after " + std::to_string(simulation.simulation_tick() - ordered) +
           ", estimates " + std::to_string(trail.hash);
}
}  // namespace

TEST(a_fuel_shipment_by_air_is_delivered_on_the_same_tick) {
    Theater theater(40000.0f);
    const EntityId post = theater.renew();
    theater.airfield(-14321.3f, 777.7f);
    verify(test_access(theater.simulation).request_fuel_shipment(kElite), "ordered");
    const std::string got = run_shipment(theater, post, fl(fx(-14321.3f)), fl(fx(777.7f)), old_flight_left);
    verify(got == "total 1232, delivered after 1232, estimates 12813815748788937539", got);
}

TEST(a_fuel_shipment_by_sea_is_delivered_on_the_same_tick) {
    Theater theater(4000.0f);
    const EntityId post = theater.renew();
    theater.port(1517.3f);
    theater.simulation.step();
    const bool sailed = test_access(theater.simulation).request_sea_fuel_shipment(kElite);
    verify(sailed, "ordered: " + theater.simulation.fuel_supply_reason(kElite));
    const std::string got = run_shipment(theater, post, -600.0f, 0.0f, old_voyage_left);
    verify(got == "total 1380, delivered after 1307, estimates 5646050378061167891", got);
}

TEST(a_unit_takes_a_depot_or_a_materials_site_on_the_same_tick) {
    // Each a site and where a unit starts: inside the 40 m, on it, a hair outside, and further off,
    // straight and aslant. The ticks are counted from the order.
    struct Start {
        float site_x, site_y, from_x, from_y;
    };
    const Start starts[] = {{500.0f, 0.0f, 480.0f, 0.0f},      {500.0f, 0.0f, 460.0f, 0.0f},
                            {500.0f, 0.0f, 459.99996f, 0.0f},  {500.0f, 0.0f, 459.0f, 0.0f},
                            {500.0f, 0.0f, 300.0f, 0.0f},      {500.0f, 0.0f, 0.0f, 0.0f},
                            {500.3f, 7.7f, 476.31f, -24.3f},   {500.3f, 7.7f, 251.1f, 190.9f},
                            {-1234.567f, 891.011f, -1290.1f, 850.0f}};
    std::string got;
    for (const bool materials : {false, true}) {
        got += materials ? "; materials" : "depot";
        for (const Start& start : starts) {
            Theater theater(40000.0f);
            theater.renew();
            Simulation& simulation = theater.simulation;
            ResourceNode node{fx(start.site_x), fx(start.site_y), Amount::from_int(1500), Amount::from_int(1500),
                              materials ? ResourceNode::Type::METAL : ResourceNode::Type::ENERGY, false};
            test_access(simulation).production_manager().add_resource_node(910, node);
            const int unit = test_access(simulation).create_unit_with_type(fx(start.from_x), fx(start.from_y), UnitType::INDUSTRIAL_ENGINEERING, kElite);
            verify(unit >= 0, "a unit");
            verify(simulation.issue_harvest_commands({static_cast<EntityId>(unit)}, kElite, fx(start.site_x), fx(start.site_y)) == 1,
                   "ordered to the site");
            const auto owner = [&]() {
                return materials ? simulation.material_sites().at(0).owner : simulation.fuel_depots().at(0).owner;
            };
            int ticks = 0;
            while (owner() != 0 && ticks < 2000) {
                simulation.step();
                ++ticks;
            }
            got += " " + std::to_string(ticks);
        }
    }
    verify(got == "depot 1 1 1 23 393 881 1 1553 97; materials 1 1 1 23 393 881 1 1553 97", got);
}
