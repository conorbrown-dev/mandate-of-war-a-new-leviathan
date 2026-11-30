#include "logistics/facility_lookup.hpp"

#include <algorithm>
#include <optional>
#include "ecs/components/faction.hpp"
#include "simulation/motion_math.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::air {

namespace {
// The side of a square of the lookup cache.
constexpr int FACILITY_LOOKUP_CELL_METRES = 128;

// An answer, and what the cache would remember of it: nothing when it was remembered already.
struct Lookup {
    FacilityLookupKey key;
    EntityId facility_id = INVALID_ENTITY;
    std::optional<FacilityLookupCacheEntry> learned;
};
}  // namespace

const FlightDeckOperations* flight_deck_operations(const ComponentManager& components, EntityId facility_id) {
    return components.get_component<FlightDeckOperations>(facility_id);
}

FlightDeckOperations* flight_deck_operations(ComponentManager& components, EntityId facility_id) {
    return components.get_component<FlightDeckOperations>(facility_id);
}

bool compatible_facility(const ComponentManager& components, EntityId observer, EntityId facility) {
    const auto* health = components.get_component<Health>(facility);
    if (health && (health->is_dead || health->current <= Amount::zero())) return false;
    const auto* owner = components.get_component<Faction>(observer);
    const auto* facility_owner = components.get_component<Faction>(facility);
    // Unowned prototype facilities are neutral; owned facilities are faction restricted.
    return !facility_owner || (owner && owner->faction_id == facility_owner->faction_id) || observer == INVALID_ENTITY;
}

size_t carrier_recovery_reservations(const ComponentManager& components, EntityId carrier_id) {
    const auto* operations = flight_deck_operations(components, carrier_id);
    if (!operations) {
        return 0;
    }
    const size_t active_landings = static_cast<size_t>(std::count_if(
        operations->active.begin(),
        operations->active.end(),
        [](const RunwayOperation& operation) {
            return operation.type == RunwayOperationType::LANDING;
        }
    ));
    return operations->landing_queue.size() + active_landings;
}

size_t carrier_deck_occupancy(const ComponentManager& components, EntityId carrier_id) {
    const auto* operations = flight_deck_operations(components, carrier_id);
    return !operations
        ? 0
        : operations->stored_aircraft.size();
}

bool carrier_has_available_recovery_slot(const ComponentManager& components, EntityId carrier_id) {
    const auto* carrier = components.get_component<Carrier>(carrier_id);
    if (!carrier || !carrier->runway_usable || carrier->deck_capacity <= 0) {
        return false;
    }
    return carrier_deck_occupancy(components, carrier_id) + carrier_recovery_reservations(components, carrier_id) <
        static_cast<size_t>(carrier->deck_capacity);
}

bool carrier_has_recovery_reservation(const ComponentManager& components, EntityId carrier_id, EntityId aircraft_id) {
    const auto* operations = flight_deck_operations(components, carrier_id);
    if (!operations) {
        return false;
    }
    if (std::find(
            operations->landing_queue.begin(),
            operations->landing_queue.end(),
            aircraft_id
        ) != operations->landing_queue.end()) {
        return true;
    }
    return std::any_of(
        operations->active.begin(),
        operations->active.end(),
        [aircraft_id](const RunwayOperation& operation) {
            return operation.type == RunwayOperationType::LANDING &&
                   operation.aircraft_id == aircraft_id;
        }
    );
}

namespace {

// The search, which writes nothing.
Lookup look_up(const ComponentManager& components, const LogisticsState& state, Fixed x, Fixed y,
               RecoveryFacility::Type type, EntityId observer) {
    const auto* owner = components.get_component<Faction>(observer);
    const FacilityLookupKey key{
        static_cast<int>(motion::grid_cell(x, FACILITY_LOOKUP_CELL_METRES)),
        static_cast<int>(motion::grid_cell(y, FACILITY_LOOKUP_CELL_METRES)),
        type,
        owner ? static_cast<int>(owner->faction_id) : -1
    };
    const auto cached = state.facility_lookup_cache.find(key);
    if (cached != state.facility_lookup_cache.end() &&
        cached->second.facility_revision == state.facility_revision &&
        compatible_facility(components, observer, cached->second.facility_id)) {
        const auto& radius = cached->second.stable_radius;
        if (!radius || motion::within(x - cached->second.origin_x, y - cached->second.origin_y, *radius)) {
            return {key, cached->second.facility_id, std::nullopt};
        }
    }

    EntityId nearest = INVALID_ENTITY;
    Fixed nearest_dx, nearest_dy;
    // The lengths of the nearest and of the next nearest, once there are such.
    Fixed nearest_distance;
    std::optional<Fixed> second_distance;
    const auto facilities = state.recovery_facilities_by_type.find(type);
    if (facilities == state.recovery_facilities_by_type.end()) {
        return {key, INVALID_ENTITY,
                FacilityLookupCacheEntry{INVALID_ENTITY, state.facility_revision, x, y, std::nullopt}};
    }

    for (EntityId entity_id : facilities->second) {   // ascending ids, so of two as near the lower is kept
        const auto* facility = components.get_component<RecoveryFacility>(entity_id);
        if (!facility || !facility->supports(type) || !compatible_facility(components, observer, entity_id)) {
            continue;
        }
        if (type == RecoveryFacility::Type::AIRBASE) {
            const auto* airbase = components.get_component<Airbase>(entity_id);
            if (!airbase || !airbase->runway_usable) {
                continue;
            }
        } else if (type == RecoveryFacility::Type::CARRIER &&
                   !carrier_has_available_recovery_slot(components, entity_id)) {
            continue;
        }

        const Fixed dx = facility->x - x, dy = facility->y - y;
        const Fixed distance = motion::length(dx, dy);
        if (nearest == INVALID_ENTITY || motion::squared_less(dx, dy, nearest_dx, nearest_dy)) {
            if (nearest != INVALID_ENTITY) second_distance = nearest_distance;
            nearest_distance = distance;
            nearest_dx = dx;
            nearest_dy = dy;
            nearest = entity_id;
        } else if (!second_distance || distance < *second_distance) {
            second_distance = distance;
        }
    }

    // Half the lead over the next nearest: within that of here the answer cannot change.
    std::optional<Fixed> stable_radius;
    if (second_distance) {
        stable_radius = Fixed::from_raw(mow::sim::max(Fixed::zero(), *second_distance - nearest_distance).raw() / 2);
    }
    return {key, nearest, FacilityLookupCacheEntry{nearest, state.facility_revision, x, y, stable_radius}};
}

}  // namespace

EntityId find_nearest_recovery_facility(const LogisticsWorld& w, Fixed x, Fixed y, RecoveryFacility::Type type, EntityId observer) {
    const Lookup lookup = look_up(w.components, w.state, x, y, type, observer);
    if (lookup.learned) {
        ++w.state.facility_lookup_cache_misses;
        w.state.facility_lookup_cache[lookup.key] = *lookup.learned;
    } else {
        ++w.state.facility_lookup_cache_hits;
    }
    return lookup.facility_id;
}

EntityId peek_nearest_recovery_facility(const ComponentManager& components, const LogisticsState& state, Fixed x,
                                        Fixed y, RecoveryFacility::Type type, EntityId observer) {
    return look_up(components, state, x, y, type, observer).facility_id;
}

EntityId find_nearest_aircraft_recovery_facility(const LogisticsWorld& w, Fixed x, Fixed y, EntityId observer) {
    const EntityId airbase = find_nearest_recovery_facility(w, x, y, RecoveryFacility::Type::AIRBASE, observer);
    const EntityId carrier = find_nearest_recovery_facility(w, x, y, RecoveryFacility::Type::CARRIER, observer);
    if (airbase == INVALID_ENTITY) {
        return carrier;
    }
    if (carrier == INVALID_ENTITY) {
        return airbase;
    }

    auto* airbase_facility = w.components.get_component<RecoveryFacility>(airbase);
    auto* carrier_facility = w.components.get_component<RecoveryFacility>(carrier);
    if (!airbase_facility) {
        return carrier_facility ? carrier : INVALID_ENTITY;
    }
    if (!carrier_facility) {
        return airbase;
    }

    return motion::squared_less(carrier_facility->x - x, carrier_facility->y - y,
                                airbase_facility->x - x, airbase_facility->y - y) ? carrier : airbase;
}

EntityId find_aircraft_recovery_facility(const LogisticsWorld& w, EntityId aircraft_id, const Aircraft& aircraft) {
    if (aircraft.target_base != INVALID_ENTITY &&
        compatible_facility(w.components, aircraft_id, aircraft.target_base) &&
        w.components.get_component<Carrier>(aircraft.target_base) &&
        carrier_has_recovery_reservation(w.components, aircraft.target_base, aircraft_id)) {
        return aircraft.target_base;
    }
    return find_nearest_aircraft_recovery_facility(w, aircraft.x, aircraft.y, aircraft_id);
}

}  // namespace rts::air
