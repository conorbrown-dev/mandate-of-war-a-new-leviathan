#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>

#include "simulation/number_types.hpp"
#include "ecs/component_manager.hpp"
#include "ecs/components/orders.hpp"
#include "ecs/entity.hpp"
#include "mow/sim/bytes.hpp"
#include "simulation/airfield_approach.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts {

// A build an engineer has handed to the production line. A log, appended in the order
// it happened, so the presentation can ask "what has been placed since index N".
struct PlacedBuild {
    EntityId engineer = INVALID_ENTITY;
    uint16_t build_type = 0;
    Position target{};
};

// The order tables as one value: what the order section of a save holds. The match does not keep
// them like this. It keeps each as a component (ecs/components/orders.hpp) and the log of placed
// builds in its world resources; collect_orders() and place_orders() go between the two. The tables
// are ordered by entity id.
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
// The same bytes, written straight from the components and the log.
void write_orders(mow::sim::ByteWriter& out, const ComponentManager& components, const std::vector<PlacedBuild>& placed);
// Replaces `state`. False on a short or malformed buffer.
bool read_order_state(mow::sim::ByteReader& in, OrderState& state);
OrderState collect_orders(const ComponentManager& components, const std::vector<PlacedBuild>& placed);
// Gives every entity named in `orders` its components and replaces the log.
void place_orders(OrderState&& orders, ComponentManager& components, std::vector<PlacedBuild>& placed);

} // namespace rts
