#pragma once
// Logistics: can an aircraft still get home, and what it would take.

#include "logistics/logistics_state.hpp"
#include "logistics/logistics_world.hpp"
#include "pathfinding/pathfinding.hpp"

namespace rts::air {

// The way home to a facility the aircraft may use, with its reserve. It writes the aircraft's
// predicted figures, its cached estimate (a component, saved and hashed) and the lookup cache.
SafeReturnEstimate estimate_safe_return(const LogisticsWorld& w, EntityId aircraft_id, const Pathfinding& pathfinding);

}  // namespace rts::air
