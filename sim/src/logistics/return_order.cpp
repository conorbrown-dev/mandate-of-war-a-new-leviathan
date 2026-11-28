#include "logistics/return_order.hpp"

#include "data/balance_rules.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/naval_vessel.hpp"
#include "ecs/components/recovery_facility.hpp"
#include "ecs/components/resources.hpp"
#include "logistics/flight_orders.hpp"
#include "simulation/motion_math.hpp"

namespace rts::air {

void return_unit(const ReturnOrderWorld& w, EntityId entity) {
    ComponentManager& components = w.movement.components;
    LogisticsManager& logistics = w.movement.logistics;
    const auto* owner = components.get_component<Faction>(entity);
    if (!owner) return;
    const auto base = w.production.faction_line(owner->faction_id);
    if (base == INVALID_ENTITY) return;

    const auto* base_pos = components.get_component<Position>(base);
    if (!base_pos) return;

    if (auto* vessel = components.get_component<NavalVessel>(entity)) {
        const EntityId naval_base = logistics.find_nearest_recovery_facility(
            vessel->x, vessel->y, RecoveryFacility::Type::NAVAL_BASE, entity
        );
        const auto* facility = components.get_component<RecoveryFacility>(naval_base);
        if (!facility) return;
        if (!motion::within(vessel->x - facility->x, vessel->y - facility->y,
                            facility->max_recovery_distance)) return;
        auto funds = w.production.storages().find(base);
        const Amount fuel_cost = mow::sim::max(Amount::zero(), vessel->max_fuel - vessel->fuel);
        const Amount material_cost = mow::sim::product(fuel_cost, balance_rules().economy.naval_resupply_material_per_fuel);
        if (funds != w.production.storages().end() && funds->second.energy_storage >= fuel_cost &&
            funds->second.metal_storage >= material_cost) {
            funds->second.energy_storage -= fuel_cost;
            funds->second.metal_storage -= material_cost;
            // TEMPORARY Phase-2 bridge: naval recovery still consumes its
            // legacy logistics budget, so preserve the canonical Materials
            // snapshot until the logistics fuel migration removes this path.
            funds->second.tactical.materials.current = funds->second.metal_storage;
            logistics.resupply_naval_vessel(entity, fuel_cost);
        }
        movement::stop_unit(w.combat, components, entity);
        return;
    }

    if (components.get_component<Aircraft>(entity)) {
        auto estimate = logistics.estimate_safe_return(entity, w.movement.grids.ground);
        if (estimate.facility_id != INVALID_ENTITY) {
            movement::stop_unit(w.combat, components, entity);
            logistics.order_aircraft_return(entity, estimate.facility_id);
        } else {
            begin_airfield_return(w.movement, entity);
        }
        return;
    }

    const auto* at = components.get_component<Position>(entity);
    const Fixed return_radius = balance_rules().orders.return_stop_radius;
    if (motion::within((at ? at->x : Fixed::zero()) - base_pos->x,
                       (at ? at->y : Fixed::zero()) - base_pos->y, return_radius)) {
        movement::stop_unit(w.combat, components, entity);
    } else {
        movement::move_unit(w.movement, entity, base_pos->x, base_pos->y);
    }
}

}  // namespace rts::air
