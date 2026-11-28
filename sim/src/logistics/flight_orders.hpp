#pragma once
// Logistics: what orders and systems do to an aircraft's flight plan.

#include "ecs/component_manager.hpp"
#include "movement/movement_orders.hpp"

namespace rts::air {

bool orbit_eligible(const ComponentManager& components, EntityId entity);
void release_recon_flight(ComponentManager& components, EntityId entity);
// Sends a plane in the air to land at its side's nearest airfield. False with none.
bool begin_airfield_return(const movement::MovementWorld& w, EntityId entity);

}  // namespace rts::air
