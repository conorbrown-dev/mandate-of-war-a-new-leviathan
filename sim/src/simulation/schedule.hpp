#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "simulation/coord.hpp"

namespace rts {

// One tick is these systems, in this order, every tick. The order is a gameplay
// rule: a unit that moves in Prediction is shot at in Combat the same tick, and
// a unit destroyed in Combat is gone before Economy counts the cap. Do not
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
    Prediction,
    EngineerBuilds,
    Combat,
    Roads,
    Territory,
    ControlPoints,
    Reinforcements,
    FuelSupply,
    PowerGrid,
    Ports,
    ReconFlights,
    FerryFlights,
    AirDiscipline,
    MatchResult,
    VisionRefresh,
    PlayerIntelligence,
    // Aircraft recovery, then what everyone can afford.
    Logistics,
    Economy,
    // Decisions and bookkeeping last, so they see the finished tick.
    Ai,
    MatchRecord,
    NetworkUpdate,
};

// The length of one tick. 20 ticks per second; changing it changes every
// golden hash.
inline constexpr Coord kTickMilliseconds = 50.0f;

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
