#include "logistics/air_discipline_system.hpp"

#include "data/balance_rules.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "logistics/flight_orders.hpp"
#include "logistics/logistics.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/number_types.hpp"
#include "simulation/transport_timing.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::air {

void air_discipline_system(const AirDisciplineWorld& w) {
    // Send a plane home while it still has the fuel (and airframe hours) to
    // get there, with a margin for the leg it flies before the order lands.
    const AirRules& air = balance_rules().air;
    // The sums are single precision, as they have always been: they decide the tick a plane turns.
    const legacy::Single reserve_fraction = legacy::Single::from_ratio(air.return_reserve_factor.raw(), Amount::kOneRaw);
    for (const auto plane : w.movement.components.entities_with<Aircraft>(w.entities.get_entities())) {
        const auto* aircraft = w.movement.components.get_component<Aircraft>(plane);
        const auto* position = w.movement.components.get_component<Position>(plane);
        const auto* owner = w.movement.components.get_component<Faction>(plane);
        if (!aircraft || !position || !owner || aircraft->status != Aircraft::Status::AIRBORNE ||
            aircraft->type != Aircraft::Type::CONVENTIONAL || aircraft->mission == Aircraft::Mission::RECON ||
            w.movement.orders.ferry_flights.contains(plane) || aircraft->cruise_speed <= Fixed::zero()) continue;
        Fixed ax, ay;
        if (!movement::nearest_friendly_airfield(w.movement.territory, owner->faction_id, position->x, position->y, ax, ay)) continue;
        // Reserve for the curved approach, straight final and rollout too.
        // A straight-line estimate sent fighters home too late to fly a circuit.
        const auto distance = legacy::Single::from_fixed(motion::length(
            transport::single_rounded(ax) - position->x, transport::single_rounded(ay) - position->y));
        const legacy::Single cruise = legacy::Single::from_fixed(aircraft->cruise_speed);
        const legacy::Single most = transport::single_whole(air.return_approach_speed);
        const legacy::Single approach = most < cruise ? most : cruise;
        const legacy::Single seconds = (distance + legacy::Single::from_fixed(air.return_reserve_distance)) / approach +
                                       transport::single_whole(air.return_pattern_seconds);
        const legacy::Single with_margin = seconds * reserve_fraction + transport::single_whole(air.return_reserve_seconds);
        const Fixed reserve = with_margin.to_fixed();
        const bool low_fuel = aircraft->fuel <= mow::sim::times(aircraft->fuel_consumption_rate, reserve);
        const bool low_material = aircraft->material_consumption_rate > Amount::zero() &&
            aircraft->material <= mow::sim::times(aircraft->material_consumption_rate, reserve);
        const bool low_time = aircraft->max_airborne_ticks > 0 &&
            single_ms_of_ticks(aircraft->max_airborne_ticks) - single_ms_of_ticks(aircraft->airborne_ticks) <=
                with_margin * transport::single_whole(1000);
        if (low_fuel || low_material || low_time) begin_airfield_return(w.movement, plane);
    }
}

}  // namespace rts::air
