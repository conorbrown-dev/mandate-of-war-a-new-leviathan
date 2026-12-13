#include "logistics/return_order.hpp"

#include "data/balance_rules.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/naval_vessel.hpp"
#include "ecs/components/recovery_facility.hpp"
#include "ecs/components/resources.hpp"
#include "logistics/flight_orders.hpp"
#include "logistics/vtol_return.hpp"
#include "simulation/motion_math.hpp"

namespace rts::air {

void return_unit(const ReturnOrderWorld& w, EntityId entity) {
    ComponentManager& components = w.movement.components;
    const LogisticsWorld& logistics = w.movement.logistics;
    const auto* owner = components.get_component<Faction>(entity);
    if (!owner) return;
    // A VTOL is dealt with first: with an airfield to go to it needs no command post.
    if (auto* aircraft = components.get_component<Aircraft>(entity);
        aircraft && aircraft->type == Aircraft::Type::VTOL) {
        VtolRecoveryPoint point;
        if (aircraft->status != Aircraft::Status::AIRBORNE ||
            !vtol_recovery_point({logistics, w.movement.territory, w.production}, entity, point)) return;
        movement::stop_unit(components, entity);
        components.remove_component<AirOrbit>(entity);
        aircraft->status = Aircraft::Status::RETURNING;
        aircraft->mission = Aircraft::Mission::REFUEL;
        aircraft->target_base = point.facility;
        return;
    }
    const auto base = construction::faction_line(w.production, owner->faction_id);
    if (base == INVALID_ENTITY) return;

    const auto* base_pos = components.get_component<Position>(base);
    if (!base_pos) return;

    if (auto* vessel = components.get_component<NavalVessel>(entity)) {
        const EntityId naval_base = find_nearest_recovery_facility(logistics, 
            vessel->x, vessel->y, RecoveryFacility::Type::NAVAL_BASE, entity
        );
        const auto* facility = components.get_component<RecoveryFacility>(naval_base);
        if (!facility) return;
        if (!motion::within(vessel->x - facility->x, vessel->y - facility->y,
                            facility->max_recovery_distance)) return;
        auto funds = w.production.storages.find(base);
        const Amount fuel_cost = mow::sim::max(Amount::zero(), vessel->max_fuel - vessel->fuel);
        const Amount material_cost = mow::sim::product(fuel_cost, balance_rules().economy.naval_resupply_material_per_fuel);
        if (funds != w.production.storages.end() && funds->second.energy_storage >= fuel_cost &&
            funds->second.metal_storage >= material_cost) {
            funds->second.energy_storage -= fuel_cost;
            funds->second.metal_storage -= material_cost;
            // TEMPORARY Phase-2 bridge: naval recovery still consumes its
            // legacy logistics budget, so preserve the canonical Materials
            // snapshot until the logistics fuel migration removes this path.
            funds->second.tactical.materials.current = funds->second.metal_storage;
            resupply_naval_vessel(logistics.components, entity, fuel_cost);
        }
        movement::stop_unit(components, entity);
        return;
    }

    if (components.get_component<Aircraft>(entity)) {
        auto estimate = estimate_safe_return(logistics, entity, w.movement.grids.ground);
        if (estimate.facility_id != INVALID_ENTITY) {
            movement::stop_unit(components, entity);
            order_aircraft_return(logistics, entity, estimate.facility_id);
        } else {
            begin_airfield_return(w.movement, entity);
        }
        return;
    }

    const auto* at = components.get_component<Position>(entity);
    const Fixed return_radius = balance_rules().orders.return_stop_radius;
    if (motion::within((at ? at->x : Fixed::zero()) - base_pos->x,
                       (at ? at->y : Fixed::zero()) - base_pos->y, return_radius)) {
        movement::stop_unit(components, entity);
    } else {
        movement::move_unit(w.movement, entity, base_pos->x, base_pos->y);
    }
}

}  // namespace rts::air
