#pragma once
// Logistics: what orders and systems do to an aircraft's flight plan.

#include "ecs/component_manager.hpp"
#include "movement/movement_orders.hpp"

namespace rts::air {

bool orbit_eligible(const ComponentManager& components, EntityId entity);
// A move order to an aircraft on the ground gets it into the air: a VTOL at once, any other by the
// nearest strip it can use. Nothing for anything else.
void launch_if_parked(const movement::MovementWorld& w, EntityId entity);
// A recon flight is given a new point: it flies straight there and spends the rest of its time on
// station there. The unit must have a flight. The point is held to the map.
void retask_recon_flight(const movement::MovementWorld& w, EntityId plane, Fixed x, Fixed y);
void release_recon_flight(ComponentManager& components, EntityId entity);
// Sends a plane in the air to land at its side's nearest airfield. False with none.
bool begin_airfield_return(const movement::MovementWorld& w, EntityId entity);

}  // namespace rts::air
