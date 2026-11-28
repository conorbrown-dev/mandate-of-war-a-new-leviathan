#pragma once
// What logistics remembers between ticks, as plain data: a world resource (simulation/world.hpp).
// LogisticsManager is the system that works on it. Maps are ordered, by entity id or by their key.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <tuple>
#include <vector>

#include "ecs/components/intelligence.hpp"
#include "ecs/components/recovery_facility.hpp"
#include "ecs/entity.hpp"
#include "simulation/number_types.hpp"

namespace rts {

struct SafeReturnEstimate {
    EntityId facility_id = INVALID_ENTITY;
    // The way home with its reserve; unset when there is none.
    std::optional<Fixed> distance;
    // Amount::max() when there is no way home.
    Amount energy_cost = Amount::max();
    Amount material_cost = Amount::max();
    // The single-precision milliseconds of the flight, held exactly; unset when there is none.
    std::optional<Fixed> flight_time_ms;
    bool safe = false;
};

enum class RunwayOperationType {
    TAKEOFF,
    LANDING
};

struct RunwayOperation {
    EntityId aircraft_id = INVALID_ENTITY;
    RunwayOperationType type = RunwayOperationType::TAKEOFF;
    uint32_t remaining_ticks = 0;
};

struct FlightDeckOperations {
    std::deque<EntityId> takeoff_queue;
    std::deque<EntityId> landing_queue;
    std::vector<RunwayOperation> active;
    std::vector<EntityId> recovering;
    std::vector<EntityId> stored_aircraft;
};

struct FacilityLookupKey {
    int x = 0;
    int y = 0;
    RecoveryFacility::Type type = RecoveryFacility::Type::AIRBASE;
    int faction = -1;

    bool operator<(const FacilityLookupKey& other) const {
        return std::tie(type, faction, x, y) < std::tie(other.type, other.faction, other.x, other.y);
    }
};

struct FacilityLookupCacheEntry {
    EntityId facility_id = INVALID_ENTITY;
    uint64_t facility_revision = 0;
    // Where the lookup was asked from: a unit's place.
    Fixed origin_x;
    Fixed origin_y;
    // The answer holds this far from there; unset when it holds anywhere.
    std::optional<Fixed> stable_radius = Fixed();
};

struct SafeReturnCacheEntry {
    // Where the aircraft was.
    Fixed x;
    Fixed y;
    Fixed facility_x;
    Fixed facility_y;
    Fixed cruise_speed;
    Amount energy_rate;
    Amount material_rate;
    uint64_t facility_revision = 0;
    SafeReturnEstimate estimate;
};

// Two more tables of logistics are components in a match, and a save writes them in logistics'
// section: a flight deck's queues (FlightDeckOperations, on the facility) and an aircraft's cached
// way home (SafeReturnCacheEntry, on the aircraft). A load collects them here, ascending by id.
struct LogisticsTables {
    std::map<EntityId, FlightDeckOperations> flight_decks;
    std::map<EntityId, SafeReturnCacheEntry> safe_returns;
};

// The two caches (the lookups here and the aircraft's) are saved and hashed: an estimate is reused while its aircraft stays near, so a
// cold cache can answer differently from a warm one. The hit and miss counts are diagnostics: they
// are not saved.
struct LogisticsState {
    std::map<RecoveryFacility::Type, std::vector<EntityId>> recovery_facilities_by_type;
    std::map<FacilityLookupKey, FacilityLookupCacheEntry> facility_lookup_cache;
    std::map<EntityId, Intelligence> intelligence_memory;
    std::uint64_t facility_revision = 0;
    std::size_t safe_return_cache_hits = 0;
    std::size_t safe_return_cache_misses = 0;
    std::size_t facility_lookup_cache_hits = 0;
    std::size_t facility_lookup_cache_misses = 0;
    std::size_t crashed_aircraft_count = 0;
    std::size_t stranded_naval_count = 0;
};

}  // namespace rts
