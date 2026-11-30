#pragma once
// A TEST FIXTURE: logistics' functions with their world kept beside them. It decides nothing; each
// member passes its world to the rule of the same name (logistics/*.hpp). One made by itself holds
// its own state and does nothing until it is given components; one made for a match works on the
// match's. It also keeps the two plain aircraft and ship that tests stage with.

#include <memory>
#include <vector>

#include "logistics/logistics.hpp"
#include "logistics/logistics_system.hpp"
#include "mow/sim/bytes.hpp"

namespace rts {

class LogisticsRig {
public:
    LogisticsRig() : own_(std::make_unique<LogisticsState>()), state_(own_.get()) {}
    LogisticsRig(LogisticsState& state, ComponentManager& components) : state_(&state), components_(&components) {}
    void set_component_manager(ComponentManager* components) { components_ = components; }

    // What the rules are given: the components and the state this rig works on.
    air::LogisticsWorld world() const { return {*components_, *state_}; }

    void write(mow::sim::ByteWriter& out) const { write_logistics(out, *state_, components_); }
    bool read(mow::sim::ByteReader& in, LogisticsTables& tables) { return read_logistics(in, *state_, tables); }
    void place_tables(LogisticsTables&& tables) {
        if (components_) place_logistics_tables(*components_, std::move(tables));
    }

    SafeReturnEstimate estimate_safe_return(EntityId aircraft, const Pathfinding& pathfinding) {
        return components_ ? air::estimate_safe_return(world(), aircraft, pathfinding) : SafeReturnEstimate{};
    }
    bool is_safe_return(EntityId aircraft, const Pathfinding& pathfinding) {
        return estimate_safe_return(aircraft, pathfinding).safe;
    }
    Amount estimate_return_cost(EntityId aircraft, const Pathfinding& pathfinding) {
        return estimate_safe_return(aircraft, pathfinding).energy_cost;
    }
    void batch_safe_return_check(const std::vector<EntityId>& aircraft, const Pathfinding& pathfinding) {
        for (const EntityId id : aircraft) is_safe_return(id, pathfinding);
    }

    EntityId find_nearest_recovery_facility(Fixed x, Fixed y, RecoveryFacility::Type type,
                                            EntityId observer = INVALID_ENTITY) {
        return components_ ? air::find_nearest_recovery_facility(world(), x, y, type, observer) : INVALID_ENTITY;
    }
    EntityId find_nearest_aircraft_recovery_facility(Fixed x, Fixed y, EntityId observer = INVALID_ENTITY) {
        return components_ ? air::find_nearest_aircraft_recovery_facility(world(), x, y, observer) : INVALID_ENTITY;
    }
    bool compatible_facility(EntityId observer, EntityId facility) const {
        return components_ && air::compatible_facility(*components_, observer, facility);
    }
    bool update_recovery_facility_position(EntityId facility, Fixed x, Fixed y) {
        return components_ && air::update_recovery_facility_position(world(), facility, x, y);
    }
    bool set_airbase_runway_usable(EntityId airbase, bool usable) {
        return components_ && air::set_airbase_runway_usable(world(), airbase, usable);
    }

    void update_intelligence(EntityId entity, Fixed x, Fixed y, std::uint32_t tick,
                             FactionId observer = FactionId::ELITE_PRECISION) {
        if (components_) air::update_intelligence(world(), entity, x, y, tick, observer);
    }
    Intelligence* get_intelligence(EntityId entity) {
        return components_ ? air::find_intelligence(world(), entity) : nullptr;
    }
    std::vector<Intelligence> intelligence_snapshot() const {
        return air::intelligence_snapshot(*components_, *state_);
    }
    void archive_intelligence(EntityId entity) {
        if (components_) air::archive_intelligence(world(), entity);
    }
    void clear_intelligence_memory(EntityId entity) { air::clear_intelligence_memory(*state_, entity); }

    // One tick, as the logistics system does it.
    void update_aircraft_endurance(EntityId aircraft) {
        if (components_) air::aircraft_endurance(world(), aircraft);
    }
    void update_naval_endurance(EntityId vessel) {
        if (components_) air::naval_endurance(world(), vessel);
    }
    void update_all() {
        if (components_) air::logistics_system(world());
    }
    void resupply_naval_vessel(EntityId vessel, Amount fuel) {
        if (components_) air::resupply_naval_vessel(*components_, vessel, fuel);
    }

    void add_airbase(EntityId id, const Airbase& airbase) {
        if (components_) air::add_airbase(world(), id, airbase);
    }
    void add_carrier(EntityId id, const Carrier& carrier) {
        if (components_) air::add_carrier(world(), id, carrier);
    }
    void add_naval_base(EntityId id, Fixed x, Fixed y, Fixed max_recovery_distance) {
        if (components_) air::add_naval_base(world(), id, x, y, max_recovery_distance);
    }

    bool embark_aircraft(EntityId aircraft, EntityId carrier) {
        return components_ && air::embark_aircraft(world(), aircraft, carrier);
    }
    bool queue_aircraft_for_takeoff(EntityId aircraft, EntityId facility) {
        return components_ && air::queue_aircraft_for_takeoff(world(), aircraft, facility);
    }
    bool order_aircraft_return(EntityId aircraft, EntityId facility) {
        return components_ && air::order_aircraft_return(world(), aircraft, facility);
    }
    bool queue_aircraft_for_landing(EntityId aircraft, EntityId facility) {
        return components_ && air::queue_aircraft_for_landing(world(), aircraft, facility);
    }
    bool launch_vtol(EntityId aircraft) { return components_ && air::launch_vtol(*components_, aircraft); }
    bool land_vtol(EntityId aircraft) { return components_ && air::land_vtol(*components_, aircraft); }
    std::size_t takeoff_queue_size(EntityId facility) const {
        return components_ ? air::takeoff_queue_size(*components_, facility) : 0;
    }
    std::size_t landing_queue_size(EntityId facility) const {
        return components_ ? air::landing_queue_size(*components_, facility) : 0;
    }
    std::size_t active_runway_operations(EntityId facility) const {
        return components_ ? air::active_runway_operations(*components_, facility) : 0;
    }
    std::size_t carrier_deck_occupancy(EntityId carrier) const {
        return components_ ? air::carrier_deck_occupancy(*components_, carrier) : 0;
    }
    std::size_t carrier_recovery_reservations(EntityId carrier) const {
        return components_ ? air::carrier_recovery_reservations(*components_, carrier) : 0;
    }
    void remove_aircraft(EntityId aircraft) {
        if (components_) air::remove_aircraft(world(), aircraft);
    }

    std::size_t safe_return_cache_hits() const { return state_->safe_return_cache_hits; }
    std::size_t safe_return_cache_misses() const { return state_->safe_return_cache_misses; }
    std::size_t facility_lookup_cache_hits() const { return state_->facility_lookup_cache_hits; }
    std::size_t facility_lookup_cache_misses() const { return state_->facility_lookup_cache_misses; }
    std::size_t crashed_aircraft_count() const { return state_->crashed_aircraft_count; }
    std::size_t stranded_naval_count() const { return state_->stranded_naval_count; }
    void reset_counters() { state_->crashed_aircraft_count = 0; state_->stranded_naval_count = 0; }

    // An airborne aircraft on patrol with a full tank, for a test to stage.
    void add_aircraft(EntityId id, Fixed x, Fixed y, Amount fuel) {
        if (!components_) return;
        Aircraft aircraft{};
        aircraft.x = x;
        aircraft.y = y;
        aircraft.fuel = fuel;
        aircraft.max_fuel = Amount::from_int(100);
        aircraft.fuel_consumption_rate = Amount::from_ratio(1, 2);
        aircraft.material = Amount::from_int(20);
        aircraft.max_material = Amount::from_int(20);
        aircraft.material_consumption_rate = Amount::from_ratio(2, 100);
        aircraft.ammunition = Amount::from_int(10);
        aircraft.max_ammunition = Amount::from_int(10);
        aircraft.cruise_speed = Fixed::from_int(100);
        aircraft.airborne_ticks = 0;
        aircraft.max_airborne_ticks = 240 * mow::sim::kTicksPerSecond;
        aircraft.range = Fixed::from_int(200);
        aircraft.status = Aircraft::Status::AIRBORNE;
        aircraft.mission = Aircraft::Mission::PATROL;
        aircraft.target_base = INVALID_ENTITY;
        aircraft.closest_recovery_facility = INVALID_ENTITY;
        aircraft.predicted_return_energy = Amount::max();
        aircraft.predicted_return_material = Amount::max();
        aircraft.predicted_return_time_ms.reset();
        aircraft.safe_return = false;
        aircraft.queue_slot = -1;
        components_->add_component<Aircraft>(id, aircraft);
    }
    void add_naval_vessel(EntityId id, Fixed x, Fixed y, Amount fuel) {
        if (!components_) return;
        NavalVessel vessel{};
        vessel.x = x;
        vessel.y = y;
        vessel.fuel = fuel;
        vessel.max_fuel = Amount::from_int(500);
        vessel.fuel_consumption_rate = Amount::from_int(2);
        vessel.is_stranded = false;
        components_->add_component<NavalVessel>(id, vessel);
    }

private:
    std::unique_ptr<LogisticsState> own_;
    LogisticsState* state_;
    ComponentManager* components_ = nullptr;
};

}  // namespace rts
