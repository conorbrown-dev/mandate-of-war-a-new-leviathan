#pragma once
// Logistics: where an aircraft or a ship can be recovered. The rules take the components, and the
// ones that keep a cache the logistics state too.

#include <cstddef>

#include "ecs/component_manager.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/carrier.hpp"
#include "ecs/components/recovery_facility.hpp"
#include "logistics/logistics_state.hpp"
#include "logistics/logistics_world.hpp"
#include "simulation/number_types.hpp"

namespace rts::air {

// The facility's queues, or null when it has no flight deck.
FlightDeckOperations* flight_deck_operations(ComponentManager& components, EntityId facility_id);
const FlightDeckOperations* flight_deck_operations(const ComponentManager& components, EntityId facility_id);

// Whether `observer` may use the facility: it stands, and it is nobody's or its own side's.
bool compatible_facility(const ComponentManager& components, EntityId observer, EntityId facility);

// A carrier's deck: what is stored, what is on its way down, and whether another may come.
std::size_t carrier_deck_occupancy(const ComponentManager& components, EntityId carrier_id);
std::size_t carrier_recovery_reservations(const ComponentManager& components, EntityId carrier_id);
bool carrier_has_available_recovery_slot(const ComponentManager& components, EntityId carrier_id);
bool carrier_has_recovery_reservation(const ComponentManager& components, EntityId carrier_id, EntityId aircraft_id);

// The nearest facility of a type that `observer` may use, for a rule the tick is carrying out.
// Answers are remembered in the state's lookup cache, which is saved and hashed: a call writes it.
EntityId find_nearest_recovery_facility(const LogisticsWorld& w, Fixed x, Fixed y, RecoveryFacility::Type type,
                                        EntityId observer = INVALID_ENTITY);
// The same answer for a question, which may be asked on one machine only: it reads what is
// remembered and writes nothing.
EntityId peek_nearest_recovery_facility(const ComponentManager& components, const LogisticsState& state, Fixed x,
                                        Fixed y, RecoveryFacility::Type type, EntityId observer = INVALID_ENTITY);
// The nearer of the nearest airbase and the nearest carrier.
EntityId find_nearest_aircraft_recovery_facility(const LogisticsWorld& w, Fixed x, Fixed y,
                                                 EntityId observer = INVALID_ENTITY);
// Where this aircraft is going home to: the carrier holding a place for it, else the nearest.
EntityId find_aircraft_recovery_facility(const LogisticsWorld& w, EntityId aircraft_id, const Aircraft& aircraft);

}  // namespace rts::air
