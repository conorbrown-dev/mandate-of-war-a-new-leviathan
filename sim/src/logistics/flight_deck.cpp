#include "logistics/flight_deck.hpp"

namespace rts::air {

bool is_in_powered_flight(Aircraft::Status status) {
    return status == Aircraft::Status::TAKING_OFF ||
           status == Aircraft::Status::AIRBORNE ||
           status == Aircraft::Status::RETURNING ||
           status == Aircraft::Status::QUEUED_FOR_LANDING ||
           status == Aircraft::Status::LANDING;
}

Airbase* flight_deck_of(ComponentManager& components, EntityId facility_id) {
    if (auto* airbase = components.get_component<Airbase>(facility_id)) {
        return airbase;
    }
    if (auto* carrier = components.get_component<Carrier>(facility_id)) {
        return static_cast<Airbase*>(carrier);
    }
    return nullptr;
}

void update_queue_slots(ComponentManager& components, FlightDeckOperations& operations) {
    int slot = 0;
    for (EntityId aircraft_id : operations.landing_queue) {
        if (auto* aircraft = components.get_component<Aircraft>(aircraft_id)) {
            aircraft->queue_slot = slot++;
        }
    }
    for (EntityId aircraft_id : operations.takeoff_queue) {
        if (auto* aircraft = components.get_component<Aircraft>(aircraft_id)) {
            aircraft->queue_slot = slot++;
        }
    }
}

void sync_carrier_diagnostics(
    ComponentManager& components,
    EntityId carrier_id,
    const FlightDeckOperations& operations) {
    if (auto* carrier = components.get_component<Carrier>(carrier_id)) {
        carrier->deck_occupancy = static_cast<int>(operations.stored_aircraft.size());
        carrier->launch_queue_size = static_cast<int>(operations.takeoff_queue.size());
    }
}

void invalidate_facility_caches(ComponentManager& components, LogisticsState& state) {
    ++state.facility_revision;
    state.facility_lookup_cache.clear();
    // The walk goes on from each id to the next higher one that still has a way home.
    for (const EntityId id : components.view<SafeReturnCacheEntry>())
        components.remove_component<SafeReturnCacheEntry>(id);
}

}  // namespace rts::air
