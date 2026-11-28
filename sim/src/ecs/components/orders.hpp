#pragma once
// Standing movement orders and flight plans, as components of the entity they are for. Plain data:
// the movement, logistics and production systems act on them.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "ecs/entity.hpp"
#include "simulation/airfield_approach.hpp"
#include "simulation/number_types.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts {

// Where the unit is driving: its own place at the end, and the point the whole group's route is
// plotted to.
struct MoveTarget {
    Position arrival;
    Position strategic_route;
};

// Waypoints after the current move target, in driving order.
struct MoveQueue {
    std::vector<MoveTarget> legs;
};

struct PatrolOrder {
    Position origin;
    Position destination;
    bool returning = false;
};

// A recon plane flying its plan (a player order takes it off the plan).
struct ReconFlight {
    Fixed x;
    Fixed y;
    uint32_t loiter_ticks_left = 0;
    bool on_station = false;
    bool leaving = false;
    uint32_t next_leg_tick = 0;
    int leg = 0;
};

// Manufactured runway aircraft ferrying in to their side's airfield. They roll
// out on the main runway, then taxi to distinct apron slots. `sortie` marks a
// plane heading home on low fuel; with no airfield left it goes back to
// orbiting instead of leaving the map.
struct FerryFlight {
    bool leaving = false;
    bool sortie = false;
    bool landed = false;
    bool taxiing = false;
    int parking_slot = -1;
    size_t taxi_leg = 0;
    Fixed airfield_x{}, airfield_y{};
    std::optional<AirfieldApproach> approach{};
};

// A conventional aircraft cannot hold still: with no order it flies a wide
// circle that passes through the point it was sent to.
struct AirOrbit {
    Fixed cx;
    Fixed cy;
    mow::sim::Angle angle;   // the mathematical one, from +x toward +y
    Fixed radius;
};

// One thing an engineer has been told to build, and where it will stand to do it.
// build_type is a unit type below 100, a structure (build_type - 100) from 100.
struct PendingBuild {
    uint16_t build_type = 0;
    Position target{};
    Position approach{};
    // False while it waits its turn in the queue; true once the engineer is on its way.
    bool started = false;
};

// An engineer's builds in the order it will do them. The front one is under way.
struct EngineerBuilds {
    std::vector<PendingBuild> list;
};

}  // namespace rts
