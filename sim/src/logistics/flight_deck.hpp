#pragma once
// Logistics: what both the orders on a flight deck and the logistics system do to one.

#include "ecs/component_manager.hpp"
#include "ecs/components/airbase.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/carrier.hpp"
#include "logistics/logistics_state.hpp"

namespace rts::air {

bool is_in_powered_flight(Aircraft::Status status);
// The airbase, or the carrier's deck; null for anything else.
Airbase* flight_deck_of(ComponentManager& components, EntityId facility_id);
// Numbers the waiting aircraft: those to land first, then those to take off.
void update_queue_slots(ComponentManager& components, FlightDeckOperations& operations);
void sync_carrier_diagnostics(ComponentManager& components, EntityId carrier_id, const FlightDeckOperations& operations);
// A facility has changed: no cached lookup or way home may be used again.
void invalidate_facility_caches(ComponentManager& components, LogisticsState& state);

}  // namespace rts::air
