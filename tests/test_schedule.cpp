#include <algorithm>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "simulation/schedule.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

size_t position_of(SystemId id) {
    size_t index = 0;
    for (const ScheduledSystem& system : tick_schedule()) {
        if (system.id == id) return index;
        ++index;
    }
    throw std::runtime_error("system missing from the schedule");
}
}  // namespace

TEST(the_tick_schedule_is_exactly_the_documented_order) {
    // The order is a gameplay rule. Changing this list means changing the rule:
    // add a note in docs/architecture/migration-plan.md with the reason.
    const std::vector<std::string> expected{
        "advance_tick", "receive_packets", "feed_playback", "process_network_commands", "process_commands",
        "contact_grid", "movement", "separation", "engineer_builds", "combat", "casualties",
        "roads", "territory", "control_points", "reinforcements",
        "site_captures", "fuel_depot_captures", "fuel_shipments", "power_work", "power_grid",
        "port_control", "port_repairs", "port_facilities",
        "recon_flights", "ferry_flights", "air_discipline", "match_result", "vision_refresh", "player_intelligence",
        "return_legs", "logistics", "safe_return_check", "grounded_aircraft", "aircraft_crashes",
        "unit_slots", "production", "requisition", "harvest", "construction", "deliveries",
        "ai", "match_record", "network_update"};
    std::vector<std::string> actual;
    for (const ScheduledSystem& system : tick_schedule()) actual.push_back(system.name);
    check(actual == expected, "the schedule matches the order the simulation has always run in");
}

TEST(every_system_appears_once_with_a_unique_name) {
    std::set<std::string> names;
    std::set<int> ids;
    for (const ScheduledSystem& system : tick_schedule()) {
        check(names.insert(system.name).second, "names are unique");
        check(ids.insert(static_cast<int>(system.id)).second, "ids are unique");
        check(std::string(system_name(system.id)) == system.name, "system_name finds each id");
    }
    check(ids.size() == static_cast<size_t>(SystemId::NetworkUpdate) + 1, "every id in the enum is scheduled");
    check(std::string(system_name(static_cast<SystemId>(250))) == "unknown", "an invalid id has no name");
}

TEST(orders_come_in_before_the_world_moves_and_decisions_come_last) {
    check(position_of(SystemId::AdvanceTick) == 0, "the tick advances first");
    check(position_of(SystemId::ProcessCommands) < position_of(SystemId::ContactGrid), "orders apply before units move");
    check(position_of(SystemId::ContactGrid) + 1 == position_of(SystemId::Movement), "movement reads the contacts just marked");
    check(position_of(SystemId::Movement) + 1 == position_of(SystemId::Separation), "overlaps are resolved right after the step");
    check(position_of(SystemId::Separation) < position_of(SystemId::Combat), "units move, then shoot");
    check(position_of(SystemId::Combat) + 1 == position_of(SystemId::Casualties), "the dead leave right after the shooting");
    check(position_of(SystemId::Casualties) < position_of(SystemId::UnitSlots), "the dead are removed before the unit cap is counted");
    check(position_of(SystemId::PowerWork) + 1 == position_of(SystemId::PowerGrid), "work done reaches the grid the same tick");
    check(position_of(SystemId::PortControl) + 1 == position_of(SystemId::PortRepairs) &&
          position_of(SystemId::PortRepairs) + 1 == position_of(SystemId::PortFacilities), "ports change hands, are mended, then stand");
    check(position_of(SystemId::ReturnLegs) + 1 == position_of(SystemId::Logistics) &&
          position_of(SystemId::Logistics) + 1 == position_of(SystemId::SafeReturnCheck) &&
          position_of(SystemId::SafeReturnCheck) + 1 == position_of(SystemId::GroundedAircraft) &&
          position_of(SystemId::GroundedAircraft) + 1 == position_of(SystemId::AircraftCrashes), "aircraft recovery in its order");
    check(position_of(SystemId::AircraftCrashes) < position_of(SystemId::UnitSlots), "aircraft recovery precedes production");
    check(position_of(SystemId::UnitSlots) + 1 == position_of(SystemId::Production), "production sees the free slots");
    check(position_of(SystemId::Production) + 1 == position_of(SystemId::Requisition) &&
          position_of(SystemId::Requisition) + 1 == position_of(SystemId::Harvest) &&
          position_of(SystemId::Harvest) + 1 == position_of(SystemId::Construction), "what lines finished is built after they ran");
    check(position_of(SystemId::Construction) + 1 == position_of(SystemId::Deliveries), "deliveries land after construction");
    check(position_of(SystemId::SiteCaptures) + 1 == position_of(SystemId::FuelDepotCaptures) &&
          position_of(SystemId::FuelDepotCaptures) + 1 == position_of(SystemId::FuelShipments), "captures before shipments");
    check(position_of(SystemId::MatchResult) < position_of(SystemId::Ai), "the AI sees a decided match");
    check(position_of(SystemId::Ai) < position_of(SystemId::MatchRecord), "the record includes the AI's orders");
    check(position_of(SystemId::MatchRecord) < position_of(SystemId::NetworkUpdate), "the network update closes the tick");
    check(position_of(SystemId::MatchRecord) + 2 == tick_schedule().size(), "bookkeeping is the tail");
}

TEST(step_runs_every_system_once_in_schedule_order_each_tick) {
    Simulation simulation;
    simulation.start();
    simulation.enable_ai(false);
    std::vector<SystemId> seen;
    simulation.set_system_observer([&seen](SystemId id) { seen.push_back(id); });
    for (int tick = 0; tick < 3; ++tick) {
        seen.clear();
        simulation.step();
        check(seen.size() == tick_schedule().size(), "every system runs once per tick");
        for (size_t i = 0; i < seen.size(); ++i) {
            check(seen[i] == tick_schedule()[i].id, "in schedule order");
        }
    }
}

TEST(a_stopped_simulation_runs_no_systems) {
    Simulation simulation;
    int calls = 0;
    simulation.set_system_observer([&calls](SystemId) { ++calls; });
    simulation.step();
    check(calls == 0 && simulation.simulation_tick() == 0, "nothing runs and the tick does not advance before start()");
}

TEST(switching_the_ai_off_changes_what_the_ai_system_does_not_the_schedule) {
    const auto trace = [](bool ai) {
        Simulation simulation;
        simulation.start();
        simulation.enable_ai(ai);
        std::vector<SystemId> seen;
        simulation.set_system_observer([&seen](SystemId id) { seen.push_back(id); });
        simulation.step();
        return seen;
    };
    check(trace(true) == trace(false), "the same systems are scheduled either way");
}
