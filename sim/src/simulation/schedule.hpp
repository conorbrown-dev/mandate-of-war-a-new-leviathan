#pragma once

#include <cstddef>
#include <cstdint>
#include <span>


namespace rts {

// One tick is these systems, in this order, every tick. The order is a gameplay
// rule: a unit that moves in Movement is shot at in Combat the same tick, and
// a unit destroyed in Combat leaves in Casualties, before UnitSlots counts the cap. Do not
// reorder without a test and a note (see tests/test_schedule.cpp).
//
// This header and schedule.cpp depend on the standard library only. Simulation
// supplies the code for each id (Simulation::run_system); nothing here knows
// what a system does.
enum class SystemId : uint8_t {
    // Bring in this tick's orders.
    AdvanceTick,
    ReceivePackets,
    FeedPlayback,
    ProcessNetworkCommands,
    ProcessCommands,
    // Move, shoot, then the world around them.
    ContactGrid,
    Movement,
    Separation,
    EngineerBuilds,
    Combat,
    Casualties,
    Roads,
    Territory,
    ControlPoints,
    Reinforcements,
    SiteCaptures,
    FuelDepotCaptures,
    FuelShipments,
    PowerWork,
    PowerGrid,
    PortControl,
    PortRepairs,
    PortFacilities,
    ReconFlights,
    FerryFlights,
    AirDiscipline,
    MatchResult,
    VisionRefresh,
    PlayerIntelligence,
    // Aircraft recovery, then what everyone can afford.
    ReturnLegs,
    Logistics,
    SafeReturnCheck,
    GroundedAircraft,
    AircraftCrashes,
    UnitSlots,
    Production,
    Requisition,
    Harvest,
    Construction,
    Deliveries,
    // Decisions and bookkeeping last, so they see the finished tick.
    Ai,
    MatchRecord,
    NetworkUpdate,
};

struct ScheduledSystem {
    SystemId id;
    const char* name;
};

// The whole tick, in order.
std::span<const ScheduledSystem> tick_schedule();

// The schedule's name for an id, or "unknown".
const char* system_name(SystemId id);

// Runs the schedule: calls run(id) for each system, in order.
template<typename Runner>
void run_tick_schedule(Runner&& run) {
    for (const ScheduledSystem& system : tick_schedule()) run(system.id);
}

} // namespace rts
