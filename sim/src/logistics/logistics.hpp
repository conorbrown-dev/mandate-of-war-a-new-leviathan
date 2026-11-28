#pragma once

#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <tuple>

#include "simulation/number_types.hpp"
#include "logistics/logistics_state.hpp"
#include "simulation/legacy_single.hpp"
#include "mow/sim/ticks.hpp"
#include "ecs/entity.hpp"
#include "pathfinding/pathfinding.hpp"
#include "ecs/components/airbase.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/carrier.hpp"
#include "ecs/components/naval_vessel.hpp"
#include "ecs/components/intelligence.hpp"
#include "ecs/components/recovery_facility.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

class ComponentManager;

// A count of ticks as the single-precision milliseconds the airborne-time sums are made in.
inline legacy::Single single_ms_of_ticks(std::uint32_t ticks) {
    return legacy::Single::from_int(ticks) * legacy::Single::from_int(mow::sim::kTickMilliseconds);
}

class LogisticsManager {
public:
    // Every field that can change what happens next, in a fixed order, for the
    // full-state hash and save files. See src/simulation/manager_state.cpp.
    void write(mow::sim::ByteWriter& out) const;
    // The mirror of write(): replaces this state from bytes. False (state unspecified, the
    // caller discards it) when the buffer is short or names something that cannot exist.
    // The flight decks and the ways home are components: write() takes them from the ones it is bound
    // to, and read() hands them back for place_tables() once the components have been read.
    bool read(mow::sim::ByteReader& in, LogisticsTables& tables);
    void place_tables(LogisticsTables&& tables);

    LogisticsManager() : own_(std::make_unique<LogisticsState>()), state_(*own_) {}
    explicit LogisticsManager(LogisticsState& state) : state_(state) {}
    void set_component_manager(ComponentManager* cm) { component_manager_ = cm; }

    // Safe-return calculation
    bool is_safe_return(EntityId aircraft_id, const Pathfinding& pathfinding);
    Amount estimate_return_cost(EntityId aircraft_id, const Pathfinding& pathfinding);
    SafeReturnEstimate estimate_safe_return(EntityId aircraft_id, const Pathfinding& pathfinding);

    // Recovery facility lookup
    EntityId find_nearest_recovery_facility(Fixed x, Fixed y, RecoveryFacility::Type type, EntityId observer = INVALID_ENTITY);
    EntityId find_nearest_aircraft_recovery_facility(Fixed x, Fixed y, EntityId observer = INVALID_ENTITY);
    bool compatible_facility(EntityId observer, EntityId facility) const;
    bool update_recovery_facility_position(EntityId facility_id, Fixed x, Fixed y);
    bool set_airbase_runway_usable(EntityId airbase_id, bool usable);

    // Intelligence management
    void update_intelligence(EntityId entity_id, Fixed x, Fixed y, uint32_t tick);
    Intelligence* get_intelligence(EntityId entity_id);
    std::vector<Intelligence> intelligence_snapshot() const;
    std::vector<EntityId> get_stale_intelligence(uint32_t current_tick, uint32_t stale_threshold);
    void archive_intelligence(EntityId entity_id);
    void clear_intelligence_memory(EntityId entity_id);

    // Endurance updates
    void update_aircraft_endurance(EntityId aircraft_id);   // one tick
    void update_naval_endurance(EntityId vessel_id);       // one tick

    // Resupply
    void resupply_naval_vessel(EntityId vessel_id, Amount fuel);

    // Facility management
    void add_airbase(EntityId airbase_id, const Airbase& airbase);
    void add_carrier(EntityId carrier_id, const Carrier& carrier);
    void add_naval_base(EntityId base_id, Fixed x, Fixed y, Fixed max_recovery_distance);

    // Conventional fixed-wing runway/flight-deck lifecycle
    bool embark_aircraft(EntityId aircraft_id, EntityId carrier_id);
    bool queue_aircraft_for_takeoff(EntityId aircraft_id, EntityId facility_id);
    bool order_aircraft_return(EntityId aircraft_id, EntityId facility_id);
    bool queue_aircraft_for_landing(EntityId aircraft_id, EntityId facility_id);
    bool launch_vtol(EntityId aircraft_id);
    bool land_vtol(EntityId aircraft_id);
    size_t takeoff_queue_size(EntityId facility_id) const;
    size_t landing_queue_size(EntityId facility_id) const;
    size_t active_runway_operations(EntityId facility_id) const;
    size_t carrier_deck_occupancy(EntityId carrier_id) const;
    size_t carrier_recovery_reservations(EntityId carrier_id) const;
    void remove_aircraft(EntityId aircraft_id);

    size_t safe_return_cache_hits() const { return state_.safe_return_cache_hits; }
    size_t safe_return_cache_misses() const { return state_.safe_return_cache_misses; }
    size_t facility_lookup_cache_hits() const { return state_.facility_lookup_cache_hits; }
    size_t facility_lookup_cache_misses() const { return state_.facility_lookup_cache_misses; }

    // ECS convenience methods for simulation.cpp
    void add_aircraft(EntityId airbase_id, Fixed x, Fixed y, Amount fuel);
    void add_naval_vessel(EntityId vessel_id, Fixed x, Fixed y, Amount fuel);

    // Batch recovery for performance
    void batch_safe_return_check(const std::vector<EntityId>& aircraft_ids, const Pathfinding& pathfinding);
    void update_all();   // one tick

    // Counters for state verification
    size_t crashed_aircraft_count() const { return state_.crashed_aircraft_count; }
    size_t stranded_naval_count() const { return state_.stranded_naval_count; }
    void reset_counters() { state_.crashed_aircraft_count = 0; state_.stranded_naval_count = 0; }

    // Verification/assertion methods for testing
    bool verify_safe_return_calculation(EntityId aircraft_id, const Pathfinding& pathfinding,
                                        Fixed tolerance = mow::sim::fixed_ratio(1, 10));
    bool verify_crashed_state(EntityId aircraft_id, Amount expected_fuel_threshold);
    bool verify_stranded_state(EntityId vessel_id, Amount expected_fuel_threshold);
    bool verify_intelligence_staleness(EntityId intel_id, uint32_t current_tick, uint32_t ticks_since_update,
                                       Amount expected_decay_per_tick = Amount::from_raw(100000));
    int count_crashed_aircraft();
    int count_stranded_naval();

private:
    // Its own state when it is made by itself (as tests do); a match's is in MatchWorld.
    std::unique_ptr<LogisticsState> own_;
    LogisticsState& state_;
    ComponentManager* component_manager_ = nullptr;

    void update_flight_deck_operations();
    void update_recovering_aircraft(EntityId facility_id, FlightDeckOperations& operations);
    void update_queue_slots(FlightDeckOperations& operations);
    Airbase* get_flight_deck(EntityId facility_id) const;
    FlightDeckOperations* deck_of(EntityId facility_id) const;
    bool carrier_has_available_recovery_slot(EntityId carrier_id) const;
    bool carrier_has_recovery_reservation(EntityId carrier_id, EntityId aircraft_id) const;
    EntityId find_aircraft_recovery_facility(EntityId aircraft_id, const Aircraft& aircraft);
    void sync_carrier_diagnostics(EntityId carrier_id, const FlightDeckOperations& operations);
    bool is_aircraft_near_facility(const Aircraft& aircraft, EntityId facility_id) const;
    void index_recovery_facility(EntityId facility_id, RecoveryFacility::Type type);
    void invalidate_facility_caches();
    static bool is_in_powered_flight(Aircraft::Status status);
    static bool has_safe_return_reserves(const Aircraft& aircraft, const SafeReturnEstimate& estimate);
    void apply_safe_return_diagnostics(Aircraft& aircraft, const SafeReturnEstimate& estimate) const;

    static constexpr int FACILITY_LOOKUP_CELL_METRES = 128;
    static constexpr Fixed SAFE_RETURN_CACHE_DISTANCE = Fixed::from_int(25);
};

} // namespace rts
