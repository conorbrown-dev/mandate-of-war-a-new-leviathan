// What the plainer unit commands do. They need several modules at once, so they stay on the facade.
#include "simulation/simulation.hpp"
#include "data/balance_rules.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/naval_vessel.hpp"
#include "ecs/components/recovery_facility.hpp"
#include "ecs/components/resources.hpp"
#include "simulation/motion_math.hpp"

namespace rts {

void Simulation::attack_unit(EntityId entity, EntityId target_id) {
    combat_manager_.start_attack(entity, target_id, component_manager_);
}

void Simulation::patrol_unit(EntityId entity, Fixed x, Fixed y) {
    auto* position = component_manager_.get_component<Position>(entity);
    if (!position) return;
    stop_unit(entity);
    component_manager_.add_component(entity, PatrolOrder{*position, {x, y, position->z}, false});
    move_unit(entity, x, y);
}

void Simulation::return_unit(EntityId entity) {
    const auto* owner = component_manager_.get_component<Faction>(entity);
    if (!owner) return;
    const auto base = production_manager_.faction_line(owner->faction_id);
    if (base == INVALID_ENTITY) return;
    
    const auto* base_pos = component_manager_.get_component<Position>(base);
    if (!base_pos) return;
    
    if (auto* vessel = component_manager_.get_component<NavalVessel>(entity)) {
        const EntityId naval_base = logistics_manager_.find_nearest_recovery_facility(
            vessel->x, vessel->y, RecoveryFacility::Type::NAVAL_BASE, entity
        );
        const auto* facility = component_manager_.get_component<RecoveryFacility>(naval_base);
        if (!facility) return;
        if (!motion::within(vessel->x - facility->x, vessel->y - facility->y,
                            facility->max_recovery_distance)) return;
        auto funds = production_manager_.storages().find(base);
        const Amount fuel_cost = mow::sim::max(Amount::zero(), vessel->max_fuel - vessel->fuel);
        const Amount material_cost = mow::sim::product(fuel_cost, balance_rules().economy.naval_resupply_material_per_fuel);
        if (funds != production_manager_.storages().end() && funds->second.energy_storage >= fuel_cost &&
            funds->second.metal_storage >= material_cost) {
            funds->second.energy_storage -= fuel_cost;
            funds->second.metal_storage -= material_cost;
            // TEMPORARY Phase-2 bridge: naval recovery still consumes its
            // legacy logistics budget, so preserve the canonical Materials
            // snapshot until the logistics fuel migration removes this path.
            funds->second.tactical.materials.current = funds->second.metal_storage;
            logistics_manager_.resupply_naval_vessel(entity, fuel_cost);
        }
        stop_unit(entity);
        return;
    }

    if (component_manager_.get_component<Aircraft>(entity)) {
        auto estimate = logistics_manager_.estimate_safe_return(entity, grids_.ground);
        if (estimate.facility_id != INVALID_ENTITY) {
            stop_unit(entity);
            logistics_manager_.order_aircraft_return(entity, estimate.facility_id);
        } else {
            begin_airfield_return(entity);
        }
        return;
    }
    
    const Fixed return_radius = balance_rules().orders.return_stop_radius;
    if (motion::within(get_unit_x(entity) - base_pos->x,
                       get_unit_y(entity) - base_pos->y, return_radius)) {
        stop_unit(entity);
    } else {
        move_unit(entity, base_pos->x, base_pos->y);
    }
}

void Simulation::build_structure(EntityId entity, Fixed x, Fixed y, UnitType unit_type) {
    auto* faction = component_manager_.get_component<Faction>(entity);
    if (faction) order_unit(faction->faction_id, unit_type, x, y);
}

void Simulation::install_fob(EntityId entity, Fixed x, Fixed y, InstallationType installation_type) {
    auto* faction = component_manager_.get_component<Faction>(entity);
    if (!faction) return;
    
    const ForwardBaseRules& forward_base = balance_rules().forward_base;
    
    // Deduct resources from faction's economy
    if (!production_manager_.deduct_faction_resources(faction->faction_id, forward_base.material_cost, forward_base.fuel_cost)) {
        return;
    }
    
    // Add installation with construction tracking
    territorial_control_.add_installation(x, y, installation_type, faction->faction_id);
}

void Simulation::requisition_unit(EntityId entity, Fixed x, Fixed y, UnitType unit_type) {
    auto* faction = component_manager_.get_component<Faction>(entity);
    if (!faction) return;
    
    auto line_id = production_manager_.faction_line(faction->faction_id);
    if (line_id == INVALID_ENTITY) return;
    
    production_manager_.queue_requisition(line_id, faction->faction_id, unit_type, x, y);
}

void Simulation::defend_area(EntityId entity, Fixed spot_x, Fixed spot_y) {
    stop_unit(entity);
    FactionId faction = FactionId::ELITE_PRECISION;
    auto* faction_comp = component_manager_.get_component<Faction>(entity);
    if (faction_comp) faction = faction_comp->faction_id;
    const EntityId nearest_enemy = find_nearest_visible_enemy(faction, spot_x, spot_y, balance_rules().orders.defend_search_radius);
    if (nearest_enemy == 0) {
        move_unit(entity, spot_x, spot_y);
    } else {
        const auto* enemy_pos = component_manager_.get_component<Position>(nearest_enemy);
        if (enemy_pos) {
            const Fixed dx = enemy_pos->x - spot_x, dy = enemy_pos->y - spot_y;
            const Fixed dist = motion::length(dx, dy);
            if (dist > Fixed::zero()) {
                // A little way from the spot, toward the enemy.
                const Fixed stand = balance_rules().orders.defend_stand_distance;
                move_unit(entity, spot_x + dx * stand / dist, spot_y + dy * stand / dist);
            }
        }
    }
}

}  // namespace rts
