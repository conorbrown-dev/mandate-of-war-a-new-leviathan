// The ticks on which forces arriving by transport launch, are due and land: by airlift, road, rail,
// cargo ship, as a warship built at a port, and by parachute. The numbers are what the
// floating-point rules gave; the user chose to keep every one of them.
//
// Two kinds of pin. The old rules are repeated here in float, and swept over many unit types, route
// lengths and drop points, including the lengths where exact arithmetic and float disagree. And
// recorded ticks of whole journeys, in which the estimate is worked out again every tick.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "simulation/motion_math.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {

void verify(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

// ---- The only places that speak the transport API's own number type -------------------------

void set_zone(Simulation& simulation, FactionId faction, float x, float y) {
    verify(test_access(simulation).set_landing_zone(faction, fx(x), fx(y)), "the landing zone is set");
}
void set_route(Simulation& simulation, FactionId faction, Simulation::GroundTransport mode,
               float entry_x, float entry_y, float terminal_x, float terminal_y) {
    verify(test_access(simulation).configure_transport_route(faction, mode, fx(entry_x), fx(entry_y),
                                                fx(terminal_x), fx(terminal_y)),
           "the route is accepted: " + std::to_string(entry_y) + " to " + std::to_string(terminal_y));
}

// ---- The rules as the floating-point code had them -----------------------------------------

std::uint32_t old_ticks(float seconds) { return static_cast<std::uint32_t>(std::ceil(seconds * 20.0f)); }
float old_length(float ax, float ay, float bx, float by) {
    return fl(motion::length(fx(bx) - fx(ax), fx(by) - fx(ay)));
}
std::uint32_t old_air(float build) { return old_ticks(build + 20.0f); }
struct Due {
    std::uint32_t launch, arrive;
};
Due old_overland(float build, int queued, float length, float speed) {
    const float departure = build + queued * 8.0f;
    const float seconds = departure + length / speed;
    return {old_ticks(departure), old_ticks(seconds)};
}
Due old_sea(float build, int queued, float length, float speed) {
    const float departure = build + (queued / 4) * 8.0f;
    const float sailing = length / speed;
    return {old_ticks(departure), old_ticks(departure + sailing)};
}
Due old_drop(float build, float x, float entry_x, float speed) {
    const float flight = std::max(0.0f, x - entry_x - 100.0f) / speed;
    return {old_ticks(build), old_ticks(build + flight + 12.0f)};
}

// ---- A yard where orders are only placed ----------------------------------------------------

constexpr FactionId kFactions[] = {FactionId::ELITE_PRECISION, FactionId::MASS_WARFARE, FactionId::INDUSTRIAL_EXPERIMENTAL};

struct Yard {
    Simulation simulation;
    // Empties the transport queue by starting the world again.
    void renew(FactionId faction) {
        simulation.reset();
        test_access(simulation).enable_ai(false);
        verify(test_access(simulation).create_faction_base(faction, fx(0.0f), fx(0.0f)) != INVALID_ENTITY, "a command post");
        test_access(simulation).set_forces_by_transport(true);
        test_access(simulation).set_reinforcement_resources(faction, Amount::from_int(100000000), Amount::from_int(100000000));
    }
    const Simulation::InboundForce& newest() {
        verify(!simulation.inbound_forces().empty(), "an order is in transit");
        return simulation.inbound_forces().back();
    }
    std::uint32_t after(std::uint32_t tick) { return tick - simulation.simulation_tick(); }
};

std::vector<UnitType> types_where(FactionId faction, bool (*wanted)(const UnitPrototype&)) {
    std::vector<UnitType> types;
    for (int id = 0; id < 256; ++id) {
        const auto found = get_unit_prototypes().find(static_cast<UnitType>(id));
        if (found != get_unit_prototypes().end() && found->second.faction == faction && wanted(found->second)) {
            types.push_back(found->first);
        }
    }
    return types;
}
std::vector<UnitType> ground_types(FactionId faction) {
    return types_where(faction, [](const UnitPrototype& p) { return !p.is_aircraft && !p.is_naval; });
}
// The catalog's build time, bit for bit, as the compiler's own single precision.
float build_of(UnitType type) { return std::bit_cast<float>(get_unit_prototypes().at(type).build_time_seconds.bits()); }

std::string miss(const std::string& what, const Due& got, const Due& old) {
    return what + ": launch " + std::to_string(got.launch) + " arrive " + std::to_string(got.arrive) + ", float rules " +
           std::to_string(old.launch) + " and " + std::to_string(old.arrive);
}

// A running FNV-1a over a sequence of ticks.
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

TEST(airlifted_forces_are_due_on_the_same_ticks) {
    Yard yard;
    int checked = 0;
    for (const FactionId faction : kFactions) {
        for (const UnitType type : ground_types(faction)) {
            yard.renew(faction);
            set_zone(yard.simulation, faction, 60.0f, 0.0f);
            verify(test_access(yard.simulation).order_delivery(faction, type), "ordered");
            const std::uint32_t due = yard.after(yard.newest().arrive_tick);
            verify(due == old_air(build_of(type)), "airlift of unit " + std::to_string(static_cast<int>(type)) + ": " +
                   std::to_string(due) + ", float rules " + std::to_string(old_air(build_of(type))));
            ++checked;
        }
    }
    verify(checked >= 18, "every ground unit of every side was tried");
    // The figures themselves, for the build times in the data.
    const std::pair<UnitType, std::uint32_t> pinned[] = {
        {UnitType::MASS_SWARM_TANK, 500}, {UnitType::MASS_ASSAULT_VEHICLE, 550}, {UnitType::MASS_ANTI_AIR, 520},
        {UnitType::INDUSTRIAL_MBT, 600}, {UnitType::ELITE_ANTI_AIR, 640}, {UnitType::ELITE_MAIN_BATTLE_TANK, 700},
        {UnitType::ELITE_LONG_RANGE_ARTILLERY, 800}, {static_cast<UnitType>(13), 560}};
    for (const auto& [type, ticks] : pinned) {
        const FactionId faction = get_unit_prototypes().at(type).faction;
        yard.renew(faction);
        set_zone(yard.simulation, faction, 60.0f, 0.0f);
        verify(test_access(yard.simulation).order_delivery(faction, type), "ordered");
        verify(yard.after(yard.newest().arrive_tick) == ticks,
               "unit " + std::to_string(static_cast<int>(type)) + " is due after " + std::to_string(ticks) + " ticks, not " +
               std::to_string(yard.after(yard.newest().arrive_tick)));
    }
}

TEST(road_and_rail_forces_launch_and_are_due_on_the_same_ticks) {
    Yard yard;
    const FactionId faction = FactionId::ELITE_PRECISION;
    const auto types = ground_types(faction);
    verify(!types.empty(), "ground units");
    // Rail: lengths that are a whole number of ticks at 45 m/s (2.25 m each), where float rounding
    // and exact arithmetic can part, and lengths between them. Several orders queue on each.
    int disagreements = 0, checked = 0;
    for (int step = 45; step <= 8880; step += 7) {
        const float whole = 2.25f * static_cast<float>(step);
        for (const float length : {whole, std::nextafter(whole, 1.0e9f), whole + 0.7f}) {
            yard.renew(faction);
            set_route(yard.simulation, faction, Simulation::GroundTransport::RAIL, 13.5f, 0.0f, 13.5f, length);
            const float measured = old_length(13.5f, 0.0f, 13.5f, length);
            for (int queued = 0; queued < 3; ++queued) {
                const UnitType type = types[static_cast<std::size_t>(step + queued) % types.size()];
                verify(test_access(yard.simulation).order_delivery_via(faction, type, Simulation::GroundTransport::RAIL), "ordered by rail");
                const Due got{yard.after(yard.newest().launch_tick), yard.after(yard.newest().arrive_tick)};
                const Due old = old_overland(build_of(type), queued, measured, 45.0f);
                verify(got.launch == old.launch && got.arrive == old.arrive, miss("rail " + std::to_string(length), got, old));
                // What exact arithmetic would say, to show the sweep reaches the cases that matter.
                const long double exact = (static_cast<long double>(build_of(type)) + queued * 8 +
                                           static_cast<long double>(measured) / 45) * 20;
                if (static_cast<long double>(got.arrive) != std::ceil(exact - 1.0e-9L)) ++disagreements;
                ++checked;
            }
        }
    }
    verify(checked > 7000, "the sweep ran");
    verify(disagreements > 0, "the sweep includes lengths where float and exact arithmetic disagree");
    std::cout << "    (" << checked << " rail orders, " << disagreements << " of them off the exact figure)\n";
    // Road, with slanting and fractional routes and a long queue.
    const float routes[][4] = {{0.0f, 0.0f, 0.0f, 100.0f}, {0.0f, 0.0f, 100.0f, 0.5f}, {13.3f, -40.7f, 913.9f, 700.1f},
                               {0.0f, 0.0f, 0.0f, 126.25f}, {0.0f, 0.0f, 0.0f, 3550.0f}, {0.0f, 0.0f, 0.0f, 3600.0f},
                               {-5000.0f, 3000.0f, 7000.0f, -6000.0f}, {0.0f, 0.0f, 0.0f, 19999.0f}, {0.0f, 0.0f, 0.0f, 20000.0f}};
    for (const auto& route : routes) {
        yard.renew(faction);
        set_route(yard.simulation, faction, Simulation::GroundTransport::ROAD, route[0], route[1], route[2], route[3]);
        const float measured = old_length(route[0], route[1], route[2], route[3]);
        for (int queued = 0; queued < balance_rules().transport.max_inbound_forces; ++queued) {
            const UnitType type = types[static_cast<std::size_t>(queued) % types.size()];
            verify(test_access(yard.simulation).order_delivery_via(faction, type, Simulation::GroundTransport::ROAD), "ordered by road");
            const Due got{yard.after(yard.newest().launch_tick), yard.after(yard.newest().arrive_tick)};
            const Due old = old_overland(build_of(type), queued, measured, 25.0f);
            verify(got.launch == old.launch && got.arrive == old.arrive, miss("road " + std::to_string(measured), got, old));
        }
    }
    // The Broken Strait routes' own figures, first in the queue.
    for (const auto& [length, rail, road] : {std::tuple<float, std::uint32_t, std::uint32_t>{3550.0f, 1878, 3140},
                                             std::tuple<float, std::uint32_t, std::uint32_t>{3600.0f, 1900, 3180}}) {
        yard.renew(faction);
        set_route(yard.simulation, faction, Simulation::GroundTransport::RAIL, 0.0f, 0.0f, 0.0f, length);
        set_route(yard.simulation, faction, Simulation::GroundTransport::ROAD, 40.0f, 0.0f, 40.0f, length);
        verify(test_access(yard.simulation).order_delivery_via(faction, UnitType::ELITE_MAIN_BATTLE_TANK, Simulation::GroundTransport::RAIL), "rail");
        const std::uint32_t by_rail = yard.after(yard.newest().arrive_tick);
        verify(test_access(yard.simulation).order_delivery_via(faction, UnitType::ELITE_MAIN_BATTLE_TANK, Simulation::GroundTransport::ROAD), "road");
        const std::uint32_t by_road = yard.after(yard.newest().arrive_tick);
        verify(by_rail == rail && by_road == road, "the strait routes: rail " + std::to_string(by_rail) + ", road " + std::to_string(by_road));
    }
}

TEST(sea_forces_and_warships_launch_and_are_due_on_the_same_ticks) {
    Yard yard;
    const float ship_speed = 22.0f;
    int checked = 0;
    for (const FactionId faction : kFactions) {
        const auto types = ground_types(faction);
        const int side = static_cast<int>(faction);
        // Whole ticks of sailing at 22 m/s are 1.1 m apart; and the strait's own lane lengths.
        std::vector<float> lanes = {1.0f, 6000.0f, 6500.0f, 12345.678f};
        for (int step = 100; step <= 12000; step += 397) lanes.push_back(1.1f * static_cast<float>(step));
        for (const float lane : lanes) {
            yard.renew(faction);
            verify(yard.simulation.cargo_ship_type(faction) &&
                   get_unit_prototypes().at(*yard.simulation.cargo_ship_type(faction)).speed == fx(ship_speed), "the freighters make 22 m/s");
            verify(test_access(yard.simulation).add_port(1, Fixed::from_int(-120), Fixed::zero(), Fixed::from_int(-100), Fixed::zero(),
                       Fixed::from_int(-100), fx(lane), side), "a port");
            const float entry_y = fl(fx(lane));
            const float measured = old_length(-100.0f, entry_y, -100.0f, 0.0f);
            for (int queued = 0; queued < 10; ++queued) {
                const UnitType type = types[static_cast<std::size_t>(queued + checked) % types.size()];
                verify(test_access(yard.simulation).order_sea_delivery(faction, type, 1), "ordered by sea");
                const Due got{yard.after(yard.newest().launch_tick), yard.after(yard.newest().arrive_tick)};
                const Due old = old_sea(build_of(type), queued, measured, ship_speed);
                verify(got.launch == old.launch && got.arrive == old.arrive, miss("sea " + std::to_string(lane), got, old));
                ++checked;
            }
        }
        // Warships are built at the port: no voyage.
        const auto warships = types_where(faction, [](const UnitPrototype& p) { return p.is_naval && !p.cargo_transport; });
        verify(!warships.empty(), "a warship");
        for (const UnitType type : warships) {
            yard.renew(faction);
            verify(test_access(yard.simulation).add_port(1, Fixed::from_int(-120), Fixed::zero(), Fixed::from_int(-100), Fixed::zero(),
                       Fixed::from_int(-100), Fixed::from_int(150), side), "a port");
            verify(test_access(yard.simulation).order_naval_unit(faction, type), "ordered");
            const std::uint32_t due = yard.after(yard.newest().arrive_tick);
            const bool patrol_boat = get_unit_prototypes().at(type).nato_symbol == "patrol_boat";
            verify(due == old_ticks(build_of(type)) && yard.after(yard.newest().launch_tick) == due && (!patrol_boat || due == 300),
                   get_unit_prototypes().at(type).key + " is launched on its build tick, not " + std::to_string(due));
        }
    }
    verify(checked > 900, "the sweep ran");
}

namespace {
constexpr UnitType kScoutCar = static_cast<UnitType>(13);

// A match on the large theatre with spotters watching a line of drop points.
struct DropRange {
    Simulation simulation;
    DropRange() {
        test_access(simulation).configure_world_size(fx(40000.0f), fx(40000.0f));
        simulation.start();
        test_access(simulation).enable_ai(false);
        const EntityId mine = test_access(simulation).create_faction_base(FactionId::ELITE_PRECISION, fx(0.0f), fx(-9000.0f));
        const EntityId theirs = test_access(simulation).create_faction_base(FactionId::MASS_WARFARE, fx(0.0f), fx(9000.0f));
        test_access(simulation).begin_match(mine, theirs);
        test_access(simulation).set_forces_by_transport(true);
        for (const FactionId faction : kFactions) {
            if (faction == FactionId::INDUSTRIAL_EXPERIMENTAL) test_access(simulation).create_faction_base(faction, fx(9000.0f), fx(9000.0f));
            test_access(simulation).set_reinforcement_resources(faction, Amount::from_int(100000000), Amount::from_int(100000000));
        }
    }
    ~DropRange() { simulation.stop(); }
    float entry_x() {
        return fl(test_access(simulation).pathfinding().west_centre()) - fl(test_access(simulation).pathfinding().cell_extent());
    }
};
}  // namespace

TEST(paradrops_launch_and_are_first_estimated_on_the_same_ticks) {
    // Drop points where the flight is a whole number of ticks (4.5 m each at 90 m/s), and between.
    int checked = 0;
    for (const FactionId faction : kFactions) {
        const auto drops = types_where(faction, [](const UnitPrototype& p) { return p.airdrop; });
        verify(!drops.empty(), "units that can be dropped");
        DropRange range;
        const float entry = range.entry_x();
        std::vector<float> points;
        for (int n = 241; n <= 8400; n += 1163) {
            points.push_back(entry + 100.0f + 4.5f * static_cast<float>(n));
            points.push_back(entry + 100.0f + 4.5f * static_cast<float>(n) + 1.0f);
        }
        const std::optional<UnitType> spotter_type = drops.front();
        for (const float x : points) {
            const int spotter = test_access(range.simulation).create_unit_with_type(fx(x), fx(40.0f), *spotter_type, faction);
            verify(spotter >= 0, "a spotter");
            test_access(range.simulation).stop_unit(static_cast<EntityId>(spotter));
        }
        for (int tick = 0; tick < 10; ++tick) range.simulation.step();
        std::size_t next = 0;
        for (const float x : points) {
            const UnitType type = drops[next++ % drops.size()];
            if (range.simulation.inbound_count(faction) >= balance_rules().transport.max_inbound_forces) break;
            verify(test_access(range.simulation).order_paradrop(faction, type, fx(x), fx(50.0f), 1),
                   "the drop at " + std::to_string(x) + ": " + range.simulation.paradrop_refusal(faction, type, fx(x), fx(50.0f), 1));
            const auto& force = range.simulation.inbound_forces().back();
            const Due got{force.launch_tick - range.simulation.simulation_tick(),
                          force.arrive_tick - range.simulation.simulation_tick()};
            const Due old = old_drop(build_of(type), x, entry, 90.0f);
            verify(got.launch == old.launch && got.arrive == old.arrive, miss("drop at " + std::to_string(x), got, old));
            ++checked;
        }
    }
    verify(checked >= 40, "the sweep ran: " + std::to_string(checked));
}

TEST(a_whole_paradrop_flies_releases_and_lands_on_the_same_ticks) {
    DropRange range;
    Simulation& simulation = range.simulation;
    const FactionId elite = FactionId::ELITE_PRECISION;
    const int spotter = test_access(simulation).create_unit_with_type(fx(2000.0f), fx(0.0f), kScoutCar, elite);
    test_access(simulation).stop_unit(static_cast<EntityId>(spotter));
    for (int tick = 0; tick < 10; ++tick) simulation.step();
    const int before = simulation.unit_count(elite);
    verify(test_access(simulation).order_paradrop(elite, kScoutCar, fx(2100.0f), fx(50.0f), 3), "a stick of three is ordered");
    Trail estimates;
    std::uint32_t launched = 0, released = 0, landed = 0;
    for (int tick = 0; tick < 20 * 400 && !simulation.inbound_forces().empty(); ++tick) {
        simulation.step();
        if (simulation.inbound_forces().empty()) {
            landed = simulation.simulation_tick();
            break;
        }
        const auto& force = simulation.inbound_forces().front();
        if (launched == 0 && force.transport != INVALID_ENTITY) launched = simulation.simulation_tick();
        if (released == 0 && force.released) released = simulation.simulation_tick();
        estimates.add(force.arrive_tick);
    }
    verify(simulation.unit_count(elite) >= before, "the units are counted");
    verify(launched == 170 && released == 5073 && landed == 5313 && estimates.hash == 3957750946587735355ull,
           "launched " + std::to_string(launched) + " released " + std::to_string(released) + " landed " +
           std::to_string(landed) + " estimates " + std::to_string(estimates.hash));
}

TEST(a_whole_voyage_and_convoy_are_due_and_come_ashore_on_the_same_ticks) {
    Yard yard;
    const FactionId elite = FactionId::ELITE_PRECISION;
    yard.renew(elite);
    Simulation& simulation = yard.simulation;
    test_access(simulation).configure_world_size(fx(4000.0f), fx(4000.0f));
    yard.renew(elite);
    verify(test_access(simulation).add_port(1, Fixed::from_int(-600), Fixed::zero(), Fixed::from_int(-570), Fixed::zero(),
               Fixed::from_int(-570), Fixed::from_int(1500), static_cast<int>(elite)), "a port");
    simulation.step();
    // A ship leaves with the orders due to leave within twelve seconds (240 ticks) of it: the
    // artillery (20 s) sails with the scout car (8 s) ordered with it, not with one a tick later.
    verify(test_access(simulation).order_sea_delivery(elite, kScoutCar, 1), "the scout car");
    verify(test_access(simulation).order_sea_delivery(elite, UnitType::ELITE_LONG_RANGE_ARTILLERY, 1), "artillery, in time for it");
    simulation.step();
    verify(test_access(simulation).order_sea_delivery(elite, UnitType::ELITE_LONG_RANGE_ARTILLERY, 1), "artillery, a tick too late");
    verify(simulation.inbound_forces().size() == 3, "three orders");
    Trail estimates;
    std::vector<std::uint32_t> departures, landings;
    EntityId first_ship = INVALID_ENTITY;
    std::size_t aboard_first = 0, waiting = 3;
    for (int tick = 0; tick < 20 * 300 && !simulation.inbound_forces().empty(); ++tick) {
        simulation.step();
        const auto& forces = simulation.inbound_forces();
        if (first_ship == INVALID_ENTITY && !forces.empty() && forces.front().transport != INVALID_ENTITY) {
            first_ship = forces.front().transport;
            departures.push_back(simulation.simulation_tick());
            aboard_first = static_cast<std::size_t>(std::count_if(forces.begin(), forces.end(),
                [&](const Simulation::InboundForce& force) { return force.transport == first_ship; }));
        }
        if (forces.size() < waiting) {
            waiting = forces.size();
            landings.push_back(simulation.simulation_tick());
        }
        for (const auto& force : forces) estimates.add(force.arrive_tick);
    }
    std::string got = "aboard " + std::to_string(aboard_first) + ", left";
    for (const auto tick : departures) got += " " + std::to_string(tick);
    got += ", ashore";
    for (const auto tick : landings) got += " " + std::to_string(tick);
    got += ", estimates " + std::to_string(estimates.hash);
    verify(got == "aboard 2, left 161, ashore 1452 1693, estimates 3359186665709421954", got);
}
