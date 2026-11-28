#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>

#include "simulation/number_types.hpp"
#include "ecs/entity.hpp"
#include "mow/sim/bytes.hpp"
#include "simulation/airfield_approach.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts {

struct MoveTarget {
    Position arrival;
    Position strategic_route;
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

// A build an engineer has handed to the production line. A log, appended in the order
// it happened, so the presentation can ask "what has been placed since index N".
struct PlacedBuild {
    EntityId engineer = INVALID_ENTITY;
    uint16_t build_type = 0;
    Position target{};
};

// Every standing movement order and flight plan, as plain data. A world
// resource: Simulation drives it each tick and keeps none of it privately.
// All tables are ordered by entity id.
struct OrderState {
    std::map<EntityId, MoveTarget> move_targets;
    // Waypoints after the current move target, in driving order.
    std::map<EntityId, std::deque<MoveTarget>> queued_moves;
    std::map<EntityId, PatrolOrder> patrol_orders;
    std::map<EntityId, ReconFlight> recon_flights;
    std::map<EntityId, FerryFlight> ferry_flights;
    std::map<EntityId, AirOrbit> air_orbits;
    // An engineer's builds in the order it will do them. The front one is under way.
    std::map<EntityId, std::deque<PendingBuild>> pending_builds;
    std::vector<PlacedBuild> placed_builds;
};

void write_order_state(mow::sim::ByteWriter& out, const OrderState& state);
// Replaces `state`. False on a short or malformed buffer.
bool read_order_state(mow::sim::ByteReader& in, OrderState& state);

} // namespace rts
