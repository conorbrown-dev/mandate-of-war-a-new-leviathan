#pragma once
// Logistics: the facilities themselves, and orders on their flight decks. What a deck then does
// each tick is the logistics system's (logistics_system.hpp). An order that cannot be done
// returns false and changes nothing.

#include <cstddef>

#include "ecs/component_manager.hpp"
#include "ecs/components/airbase.hpp"
#include "ecs/components/carrier.hpp"
#include "logistics/logistics_world.hpp"
#include "simulation/number_types.hpp"

namespace rts::air {

// A new facility, with its recovery circle and flight deck.
void add_airbase(const LogisticsWorld& w, EntityId airbase_id, const Airbase& airbase);
void add_carrier(const LogisticsWorld& w, EntityId carrier_id, const Carrier& carrier);
void add_naval_base(const LogisticsWorld& w, EntityId base_id, Fixed x, Fixed y, Fixed max_recovery_distance);
// A facility that has moved takes what is stored on it along.
bool update_recovery_facility_position(const LogisticsWorld& w, EntityId facility_id, Fixed x, Fixed y);
bool set_airbase_runway_usable(const LogisticsWorld& w, EntityId airbase_id, bool usable);

// Conventional fixed-wing runway and flight-deck lifecycle.
bool embark_aircraft(const LogisticsWorld& w, EntityId aircraft_id, EntityId carrier_id);
bool queue_aircraft_for_takeoff(const LogisticsWorld& w, EntityId aircraft_id, EntityId facility_id);
bool order_aircraft_return(const LogisticsWorld& w, EntityId aircraft_id, EntityId facility_id);
bool queue_aircraft_for_landing(const LogisticsWorld& w, EntityId aircraft_id, EntityId facility_id);
// Lifting off a carrier frees its deck slot.
bool launch_vtol(const LogisticsWorld& w, EntityId aircraft_id);
// Landing on an airbase or carrier (`facility_id`) leaves it RECOVERING until the deck has
// serviced it; landing anywhere else leaves it ON_GROUND.
bool land_vtol(const LogisticsWorld& w, EntityId aircraft_id, EntityId facility_id = INVALID_ENTITY);
// Any new order takes a VTOL off its way home.
void abandon_vtol_return(ComponentManager& components, EntityId aircraft_id);
std::size_t takeoff_queue_size(const ComponentManager& components, EntityId facility_id);
std::size_t landing_queue_size(const ComponentManager& components, EntityId facility_id);
std::size_t active_runway_operations(const ComponentManager& components, EntityId facility_id);
// Takes an aircraft off every deck and queue, and its cached way home.
void remove_aircraft(const LogisticsWorld& w, EntityId aircraft_id);

// Fuel into a ship's tank; no order of the game reaches this yet.
void resupply_naval_vessel(ComponentManager& components, EntityId vessel_id, Amount fuel);

}  // namespace rts::air
