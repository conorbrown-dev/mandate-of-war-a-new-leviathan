#include "logistics/flight_deck_orders.hpp"

#include <algorithm>
#include "data/balance_rules.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/naval_vessel.hpp"
#include "logistics/facility_lookup.hpp"
#include "logistics/flight_deck.hpp"
#include "simulation/motion_math.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::air {

namespace {

void index_recovery_facility(LogisticsState& state, EntityId facility_id, RecoveryFacility::Type type) {
    auto& facilities = state.recovery_facilities_by_type[type];
    if (std::find(facilities.begin(), facilities.end(), facility_id) == facilities.end()) {
        facilities.push_back(facility_id);
        std::sort(facilities.begin(), facilities.end());   // total-order: each id is listed once
    }
}

bool is_aircraft_near_facility(const ComponentManager& components, const Aircraft& aircraft, EntityId facility_id) {
    auto* facility = components.get_component<RecoveryFacility>(facility_id);
    if (!facility) {
        return false;
    }
    // A returning plane comes to the edge of this circle step by step, and the tick it is inside
    // is decided here. Compared exactly, edge included.
    return motion::within(aircraft.x - facility->x, aircraft.y - facility->y, facility->max_recovery_distance);
}

}  // namespace

void add_airbase(const LogisticsWorld& w, EntityId airbase_id, const Airbase& airbase) {
    
    w.components.add_component<Airbase>(airbase_id, airbase);
    
    RecoveryFacility facility;
    facility.x = airbase.x;
    facility.y = airbase.y;
    facility.max_recovery_distance = balance_rules().air.airbase_recovery_radius;
    facility.type = RecoveryFacility::Type::AIRBASE;
    facility.capabilities = RecoveryFacility::AIR_RECOVERY;
    w.components.add_component<RecoveryFacility>(airbase_id, facility);
    w.components.add_component(airbase_id, FlightDeckOperations{});
    index_recovery_facility(w.state, airbase_id, facility.type);
    air::invalidate_facility_caches(w.components, w.state);
}

void add_carrier(const LogisticsWorld& w, EntityId carrier_id, const Carrier& carrier) {
    
    Carrier registered_carrier = carrier;
    registered_carrier.deck_occupancy = 0;
    registered_carrier.launch_queue_size = 0;
    w.components.add_component<Carrier>(carrier_id, registered_carrier);
    
    RecoveryFacility facility;
    facility.x = carrier.x;
    facility.y = carrier.y;
    facility.max_recovery_distance = balance_rules().air.carrier_recovery_radius;
    facility.type = RecoveryFacility::Type::CARRIER;
    facility.capabilities = RecoveryFacility::AIR_RECOVERY;
    w.components.add_component<RecoveryFacility>(carrier_id, facility);
    w.components.add_component(carrier_id, FlightDeckOperations{});
    index_recovery_facility(w.state, carrier_id, facility.type);
    air::invalidate_facility_caches(w.components, w.state);
}

void add_naval_base(const LogisticsWorld& w, EntityId base_id, Fixed x, Fixed y, Fixed max_recovery_distance) {
    
    if (auto* facility = w.components.get_component<RecoveryFacility>(base_id)) {
        facility->capabilities |= RecoveryFacility::NAVAL_RESUPPLY;
        facility->max_recovery_distance = mow::sim::max(facility->max_recovery_distance, max_recovery_distance);
    } else {
        RecoveryFacility naval_facility;
        naval_facility.x = x;
        naval_facility.y = y;
        naval_facility.max_recovery_distance = max_recovery_distance;
        naval_facility.type = RecoveryFacility::Type::NAVAL_BASE;
        naval_facility.capabilities = RecoveryFacility::NAVAL_RESUPPLY;
        w.components.add_component<RecoveryFacility>(base_id, naval_facility);
    }
    index_recovery_facility(w.state, base_id, RecoveryFacility::Type::NAVAL_BASE);
    air::invalidate_facility_caches(w.components, w.state);
}

bool update_recovery_facility_position(const LogisticsWorld& w, EntityId facility_id, Fixed x, Fixed y) {
    auto* facility = w.components.get_component<RecoveryFacility>(facility_id);
    if (!facility) {
        return false;
    }

    const bool moved = facility->x != x || facility->y != y;
    facility->x = x;
    facility->y = y;
    if (auto* airbase = w.components.get_component<Airbase>(facility_id)) {
        airbase->x = x;
        airbase->y = y;
    }
    if (auto* carrier = w.components.get_component<Carrier>(facility_id)) {
        carrier->x = x;
        carrier->y = y;
        if (const auto* operations = flight_deck_operations(w.components, facility_id)) {
            for (EntityId aircraft_id : operations->stored_aircraft) {
                if (auto* aircraft = w.components.get_component<Aircraft>(aircraft_id)) {
                    aircraft->x = x;
                    aircraft->y = y;
                }
                if (auto* position = w.components.get_component<Position>(aircraft_id)) {
                    position->x = x;
                    position->y = y;
                }
            }
        }
    }
    // Moving a carrier must refresh future nearest-facility lookups, but it
    // must not discard every aircraft's safe-return estimate. Those entries
    // carry both aircraft and facility positions and expire after bounded
    // movement, preserving the return-distance reserve.
    if (moved) {
        w.state.facility_lookup_cache.clear();
    }
    return true;
}

bool set_airbase_runway_usable(const LogisticsWorld& w, EntityId airbase_id, bool usable) {
    auto* airbase = w.components.get_component<Airbase>(airbase_id);
    auto* facility = w.components.get_component<RecoveryFacility>(airbase_id);
    if (!airbase || !facility || facility->type != RecoveryFacility::Type::AIRBASE) {
        return false;
    }
    if (airbase->runway_usable != usable) {
        airbase->runway_usable = usable;
        air::invalidate_facility_caches(w.components, w.state);
    }
    return true;
}

bool embark_aircraft(const LogisticsWorld& w, EntityId aircraft_id, EntityId carrier_id) {
    if (!compatible_facility(w.components, aircraft_id, carrier_id)) {
        return false;
    }
    auto* aircraft = w.components.get_component<Aircraft>(aircraft_id);
    auto* carrier = w.components.get_component<Carrier>(carrier_id);
    auto* operations = flight_deck_operations(w.components, carrier_id);
    if (!aircraft || !carrier || !operations ||
        aircraft->type != Aircraft::Type::CONVENTIONAL ||
        aircraft->status != Aircraft::Status::ON_GROUND ||
        carrier->deck_capacity <= 0 ||
        operations->stored_aircraft.size() >= static_cast<size_t>(carrier->deck_capacity) ||
        !is_aircraft_near_facility(w.components, *aircraft, carrier_id) ||
        std::find(
            operations->stored_aircraft.begin(),
            operations->stored_aircraft.end(),
            aircraft_id
        ) != operations->stored_aircraft.end()) {
        return false;
    }

    operations->stored_aircraft.push_back(aircraft_id);
    aircraft->x = carrier->x;
    aircraft->y = carrier->y;
    aircraft->target_base = carrier_id;
    if (auto* position = w.components.get_component<Position>(aircraft_id)) {
        position->x = aircraft->x;
        position->y = aircraft->y;
    }
    air::sync_carrier_diagnostics(w.components, carrier_id, *operations);
    air::invalidate_facility_caches(w.components, w.state);
    return true;
}

bool queue_aircraft_for_takeoff(const LogisticsWorld& w, EntityId aircraft_id, EntityId facility_id) {
    if (!compatible_facility(w.components, aircraft_id, facility_id)) {
        return false;
    }

    auto* aircraft = w.components.get_component<Aircraft>(aircraft_id);
    auto* flight_deck = air::flight_deck_of(w.components, facility_id);
    auto* operations = flight_deck_operations(w.components, facility_id);
    const auto* carrier = w.components.get_component<Carrier>(facility_id);
    const bool stored_on_carrier = carrier && operations &&
        std::find(
            operations->stored_aircraft.begin(),
            operations->stored_aircraft.end(),
            aircraft_id
        ) != operations->stored_aircraft.end();
    if (!aircraft || !flight_deck || !operations ||
        aircraft->type != Aircraft::Type::CONVENTIONAL || aircraft->status != Aircraft::Status::ON_GROUND ||
        aircraft->fuel < aircraft->max_fuel || aircraft->material < aircraft->max_material ||
        aircraft->ammunition < aircraft->max_ammunition || !is_aircraft_near_facility(w.components, *aircraft, facility_id) ||
        (carrier && !stored_on_carrier)) {
        return false;
    }

    operations->takeoff_queue.push_back(aircraft_id);
    aircraft->status = Aircraft::Status::QUEUED_FOR_TAKEOFF;
    aircraft->target_base = facility_id;
    air::update_queue_slots(w.components, *operations);
    air::sync_carrier_diagnostics(w.components, facility_id, *operations);
    return true;
}

bool order_aircraft_return(const LogisticsWorld& w, EntityId aircraft_id, EntityId facility_id) {
    if (!compatible_facility(w.components, aircraft_id, facility_id)) {
        return false;
    }

    auto* aircraft = w.components.get_component<Aircraft>(aircraft_id);
    auto* flight_deck = air::flight_deck_of(w.components, facility_id);
    if (!aircraft || !flight_deck || !flight_deck_operations(w.components, facility_id) ||
        aircraft->type != Aircraft::Type::CONVENTIONAL ||
        aircraft->status != Aircraft::Status::AIRBORNE) {
        return false;
    }

    aircraft->status = Aircraft::Status::RETURNING;
    aircraft->mission = Aircraft::Mission::REFUEL;
    aircraft->target_base = facility_id;
    return true;
}

bool queue_aircraft_for_landing(const LogisticsWorld& w, EntityId aircraft_id, EntityId facility_id) {
    if (!compatible_facility(w.components, aircraft_id, facility_id)) {
        return false;
    }

    auto* aircraft = w.components.get_component<Aircraft>(aircraft_id);
    auto* flight_deck = air::flight_deck_of(w.components, facility_id);
    auto* operations = flight_deck_operations(w.components, facility_id);
    const bool carrier_has_capacity =
        !w.components.get_component<Carrier>(facility_id) ||
        carrier_has_available_recovery_slot(w.components, facility_id);
    if (!aircraft || !flight_deck || !operations ||
        aircraft->type != Aircraft::Type::CONVENTIONAL || !flight_deck->runway_usable ||
        !carrier_has_capacity ||
        (aircraft->status != Aircraft::Status::RETURNING &&
         aircraft->status != Aircraft::Status::AIRBORNE) ||
        !is_aircraft_near_facility(w.components, *aircraft, facility_id)) {
        return false;
    }

    operations->landing_queue.push_back(aircraft_id);
    aircraft->status = Aircraft::Status::QUEUED_FOR_LANDING;
    aircraft->mission = Aircraft::Mission::REFUEL;
    aircraft->target_base = facility_id;
    air::update_queue_slots(w.components, *operations);
    if (w.components.get_component<Carrier>(facility_id)) {
        air::invalidate_facility_caches(w.components, w.state);
    }
    return true;
}

bool launch_vtol(const LogisticsWorld& w, EntityId aircraft_id) {
    ComponentManager& components = w.components;
    auto* aircraft = components.get_component<Aircraft>(aircraft_id);
    if (!aircraft || aircraft->type != Aircraft::Type::VTOL ||
        aircraft->status != Aircraft::Status::ON_GROUND ||
        aircraft->fuel < aircraft->max_fuel ||
        aircraft->material < aircraft->max_material ||
        aircraft->ammunition < aircraft->max_ammunition) {
        return false;
    }
    aircraft->status = Aircraft::Status::AIRBORNE;
    aircraft->mission = Aircraft::Mission::PATROL;
    aircraft->target_base = INVALID_ENTITY;
    aircraft->queue_slot = -1;
    for (const EntityId facility_id : components.view<FlightDeckOperations>()) {
        FlightDeckOperations& operations = *flight_deck_operations(components, facility_id);
        if (std::erase(operations.stored_aircraft, aircraft_id) > 0) {
            sync_carrier_diagnostics(components, facility_id, operations);
            invalidate_facility_caches(components, w.state);
        }
    }
    return true;
}

bool land_vtol(const LogisticsWorld& w, EntityId aircraft_id, EntityId facility_id) {
    ComponentManager& components = w.components;
    auto* aircraft = components.get_component<Aircraft>(aircraft_id);
    if (!aircraft || aircraft->type != Aircraft::Type::VTOL ||
        (aircraft->status != Aircraft::Status::AIRBORNE &&
         aircraft->status != Aircraft::Status::RETURNING)) {
        return false;
    }
    aircraft->status = Aircraft::Status::ON_GROUND;
    aircraft->mission = Aircraft::Mission::REFUEL;
    aircraft->target_base = INVALID_ENTITY;
    aircraft->closest_recovery_facility = INVALID_ENTITY;
    aircraft->safe_return = true;
    // On an airbase or carrier it is serviced from the deck's stores, as a fighter is.
    if (auto* operations = flight_deck_operations(components, facility_id)) {
        aircraft->status = Aircraft::Status::RECOVERING;
        aircraft->target_base = facility_id;
        operations->recovering.push_back(aircraft_id);
        // On a carrier it also takes a deck slot, and so moves with the ship.
        if (components.get_component<Carrier>(facility_id)) {
            operations->stored_aircraft.push_back(aircraft_id);
            sync_carrier_diagnostics(components, facility_id, *operations);
            invalidate_facility_caches(components, w.state);
        }
    }
    return true;
}

void abandon_vtol_return(ComponentManager& components, EntityId aircraft_id) {
    auto* aircraft = components.get_component<Aircraft>(aircraft_id);
    if (!aircraft || aircraft->type != Aircraft::Type::VTOL ||
        aircraft->status != Aircraft::Status::RETURNING) return;
    aircraft->status = Aircraft::Status::AIRBORNE;
    aircraft->mission = Aircraft::Mission::PATROL;
    aircraft->target_base = INVALID_ENTITY;
    if (auto* velocity = components.get_component<Velocity>(aircraft_id)) *velocity = Velocity{};
}

size_t takeoff_queue_size(const ComponentManager& components, EntityId facility_id) {
    const auto* operations = flight_deck_operations(components, facility_id);
    return !operations ? 0 : operations->takeoff_queue.size();
}

size_t landing_queue_size(const ComponentManager& components, EntityId facility_id) {
    const auto* operations = flight_deck_operations(components, facility_id);
    return !operations ? 0 : operations->landing_queue.size();
}

size_t active_runway_operations(const ComponentManager& components, EntityId facility_id) {
    const auto* operations = flight_deck_operations(components, facility_id);
    return !operations ? 0 : operations->active.size();
}

void remove_aircraft(const LogisticsWorld& w, EntityId aircraft_id) {
    bool carrier_capacity_changed = false;
    for (const EntityId facility_id : w.components.view<FlightDeckOperations>()) {
        FlightDeckOperations& operations = *flight_deck_operations(w.components, facility_id);
        const size_t previous_reservations = carrier_recovery_reservations(w.components, facility_id);
        const size_t previous_occupancy = operations.stored_aircraft.size();
        std::erase(operations.takeoff_queue, aircraft_id);
        std::erase(operations.landing_queue, aircraft_id);
        std::erase_if(
            operations.active,
            [aircraft_id](const RunwayOperation& operation) {
                return operation.aircraft_id == aircraft_id;
            }
        );
        std::erase(operations.recovering, aircraft_id);
        std::erase(operations.stored_aircraft, aircraft_id);
        air::update_queue_slots(w.components, operations);
        air::sync_carrier_diagnostics(w.components, facility_id, operations);
        carrier_capacity_changed = carrier_capacity_changed ||
            (w.components.get_component<Carrier>(facility_id) &&
             (previous_reservations != carrier_recovery_reservations(w.components, facility_id) ||
              previous_occupancy != operations.stored_aircraft.size()));
    }
    w.components.remove_component<SafeReturnCacheEntry>(aircraft_id);
    if (carrier_capacity_changed) {
        air::invalidate_facility_caches(w.components, w.state);
    }
}

void resupply_naval_vessel(ComponentManager& components, EntityId vessel_id, Amount fuel) {
    
    auto* vessel = components.get_component<NavalVessel>(vessel_id);
    if (!vessel) {
        return;
    }
    
    vessel->fuel = mow::sim::min(vessel->max_fuel, vessel->fuel + fuel);
    if (vessel->is_stranded && vessel->fuel > Amount::from_int(10)) {
        vessel->is_stranded = false;
    }
}

}  // namespace rts::air
