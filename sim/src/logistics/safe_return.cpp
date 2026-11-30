#include "logistics/safe_return.hpp"

#include <vector>
#include "data/balance_rules.hpp"
#include "ecs/components/aircraft.hpp"
#include "logistics/facility_lookup.hpp"
#include "logistics/flight_deck.hpp"
#include "logistics/logistics.hpp"
#include "simulation/legacy_float.hpp"
#include "simulation/motion_math.hpp"

namespace rts::air {

namespace {

// An estimate is reused while the aircraft and its facility have moved no further than this.
constexpr Fixed SAFE_RETURN_CACHE_DISTANCE = Fixed::from_int(25);

bool has_safe_return_reserves(
    const Aircraft& aircraft,
    const SafeReturnEstimate& estimate) {
    if (estimate.facility_id == INVALID_ENTITY || !estimate.flight_time_ms) {
        return false;
    }

    // Summed in single precision, whose rounding decides some of these to the tick.
    const bool has_time = aircraft.max_airborne_ticks == 0 ||
        single_ms_of_ticks(aircraft.airborne_ticks) + legacy::Single::from_fixed(*estimate.flight_time_ms) <=
            single_ms_of_ticks(aircraft.max_airborne_ticks);
    return aircraft.fuel >= estimate.energy_cost &&
           aircraft.material >= estimate.material_cost &&
           has_time;
}

void apply_safe_return_diagnostics(
    Aircraft& aircraft,
    const SafeReturnEstimate& estimate) {
    aircraft.closest_recovery_facility = estimate.facility_id;
    aircraft.predicted_return_energy = estimate.energy_cost;
    aircraft.predicted_return_material = estimate.material_cost;
    aircraft.predicted_return_time_ms = estimate.flight_time_ms;
    aircraft.safe_return = estimate.safe;
}

}  // namespace

SafeReturnEstimate estimate_safe_return(
    const LogisticsWorld& w,
    EntityId aircraft_id,
    const Pathfinding& pathfinding) {
    SafeReturnEstimate unavailable;

    auto* aircraft = w.components.get_component<Aircraft>(aircraft_id);
    if (!aircraft || !air::is_in_powered_flight(aircraft->status) ||
        aircraft->cruise_speed <= Fixed::zero() ||
        aircraft->fuel_consumption_rate < Amount::zero() || aircraft->material_consumption_rate < Amount::zero()) {
        if (aircraft) {
            apply_safe_return_diagnostics(*aircraft, unavailable);
        }
        return unavailable;
    }

    if (aircraft->type == Aircraft::Type::VTOL) {
        SafeReturnEstimate estimate;
        estimate.distance = Fixed::zero();
        estimate.energy_cost = Amount::zero();
        estimate.material_cost = Amount::zero();
        estimate.flight_time_ms = Fixed::zero();
        estimate.safe = aircraft->fuel > Amount::zero() &&
            (aircraft->material_consumption_rate <= Amount::zero() || aircraft->material > Amount::zero()) &&
            (aircraft->max_airborne_ticks == 0 ||
             aircraft->airborne_ticks < aircraft->max_airborne_ticks);
        apply_safe_return_diagnostics(*aircraft, estimate);
        return estimate;
    }

    if (const auto* cached = w.components.get_component<SafeReturnCacheEntry>(aircraft_id)) {
        const bool position_is_cached = motion::within(
            aircraft->x - cached->x, aircraft->y - cached->y, SAFE_RETURN_CACHE_DISTANCE);
        const auto* cached_facility = w.components.get_component<RecoveryFacility>(
            cached->estimate.facility_id
        );
        const bool facility_is_cached = cached_facility &&
            mow::sim::abs(cached_facility->x - cached->facility_x) <= SAFE_RETURN_CACHE_DISTANCE &&
            mow::sim::abs(cached_facility->y - cached->facility_y) <= SAFE_RETURN_CACHE_DISTANCE;
        const bool facility_available = cached_facility &&
            (cached_facility->type != RecoveryFacility::Type::CARRIER ||
             carrier_has_available_recovery_slot(w.components, cached->estimate.facility_id) ||
             carrier_has_recovery_reservation(w.components, cached->estimate.facility_id, aircraft_id));
        if (position_is_cached && facility_is_cached && facility_available &&
            cached->facility_revision == w.state.facility_revision &&
            compatible_facility(w.components, aircraft_id, cached->estimate.facility_id) &&
            cached->cruise_speed == aircraft->cruise_speed &&
            cached->energy_rate == aircraft->fuel_consumption_rate &&
            cached->material_rate == aircraft->material_consumption_rate) {
            ++w.state.safe_return_cache_hits;
            SafeReturnEstimate estimate = cached->estimate;
            estimate.safe = has_safe_return_reserves(*aircraft, estimate);
            apply_safe_return_diagnostics(*aircraft, estimate);
            return estimate;
        }
    }

    ++w.state.safe_return_cache_misses;
    SafeReturnEstimate estimate;
    estimate.facility_id = find_aircraft_recovery_facility(w, aircraft_id, *aircraft);
    auto* facility = w.components.get_component<RecoveryFacility>(estimate.facility_id);
    if (!facility) {
        apply_safe_return_diagnostics(*aircraft, estimate);
        w.components.add_component(aircraft_id, SafeReturnCacheEntry{
            aircraft->x,
            aircraft->y,
            Fixed::zero(),
            Fixed::zero(),
            aircraft->cruise_speed,
            aircraft->fuel_consumption_rate,
            aircraft->material_consumption_rate,
            w.state.facility_revision,
            estimate
        });
        return estimate;
    }

    const Fixed straight_line_distance = motion::length(facility->x - aircraft->x, facility->y - aircraft->y);
    // Use the authoritative route when the theater has a traversable path.
    // Aircraft may legitimately cross water or leave the configured grid, so
    // retain a deterministic straight-line fallback when A* has no route.
    const Fixed from_x = aircraft->x, from_y = aircraft->y;
    const int start_x = pathfinding.to_grid_x(from_x);
    const int start_y = pathfinding.to_grid_y(from_y);
    const int goal_x = pathfinding.to_grid_x(facility->x);
    const int goal_y = pathfinding.to_grid_y(facility->y);
    const bool route_query_valid = pathfinding.is_walkable(start_x, start_y) && pathfinding.is_walkable(goal_x, goal_y);
    const bool direct_route_clear = route_query_valid && pathfinding.has_line_of_sight(
        from_x, from_y, facility->x, facility->y);
    const auto route = route_query_valid && !direct_route_clear
        ? pathfinding.find_path(from_x, from_y, facility->x, facility->y)
        : std::vector<GridPoint>{};
    // The legs are added up in Fixed, where a long sum loses nothing.
    Fixed route_total;
    for (size_t i = 1; i < route.size(); ++i) {
        route_total += motion::length(route[i].first - route[i - 1].first, route[i].second - route[i - 1].second);
    }
    const Fixed travel_distance = route_total > Fixed::zero() ? route_total : straight_line_distance;
    // Reserve, speed and time are single-precision sums: the flight time decides the airborne-time
    // test above to the tick, and the costs are the rates over the same figure.
    const legacy::Single distance = legacy::Single::from_fixed(travel_distance) +
                                    legacy::Single::from_fixed(balance_rules().air.safe_return_distance_reserve);
    const legacy::Single seconds = distance / legacy::Single::from_fixed(aircraft->cruise_speed);
    estimate.distance = distance.to_fixed();
    estimate.flight_time_ms = (seconds * legacy::Single::from_int(1000)).to_fixed();
    const Fixed flight_seconds = seconds.to_fixed();
    estimate.energy_cost = mow::sim::times(aircraft->fuel_consumption_rate, flight_seconds);
    estimate.material_cost = mow::sim::times(aircraft->material_consumption_rate, flight_seconds);
    estimate.safe = has_safe_return_reserves(*aircraft, estimate);

    w.components.add_component(aircraft_id, SafeReturnCacheEntry{
        aircraft->x,
        aircraft->y,
        facility->x,
        facility->y,
        aircraft->cruise_speed,
        aircraft->fuel_consumption_rate,
        aircraft->material_consumption_rate,
        w.state.facility_revision,
        estimate
    });
    apply_safe_return_diagnostics(*aircraft, estimate);
    return estimate;
}

}  // namespace rts::air
