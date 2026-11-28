#pragma once
// Logistics: what orders and systems do to an aircraft's flight plan.

#include "ecs/component_manager.hpp"
#include "movement/movement_orders.hpp"
#include "simulation/order_state.hpp"

namespace rts::air {

bool orbit_eligible(const ComponentManager& components, const OrderState& orders, EntityId entity);
void release_recon_flight(OrderState& orders, ComponentManager& components, EntityId entity);
// Sends a plane in the air to land at its side's nearest airfield. False with none.
bool begin_airfield_return(const movement::MovementWorld& w, EntityId entity);

}  // namespace rts::air
