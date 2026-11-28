#include "simulation/number_types.hpp"
#include "production/requisition_manager.hpp"
#include "simulation/simulation.hpp"
#include "production/production_manager.hpp"

namespace rts {

void RequisitionManager::add_requisition_order(FactionId faction_id, UnitType unit_type, Fixed destination_x, Fixed destination_y, EntityId destination_entity_id) {
    RequisitionOrder order;
    order.order_id = state_.next_order_id;
    order.unit_type = unit_type;
    order.faction_id = faction_id;
    order.destination_x = destination_x;
    order.destination_y = destination_y;
    order.destination_entity_id = destination_entity_id;
    order.tick_ordered = 0;
    order.tick_estimated_completion = 0;
    order.in_progress = false;
    order.completed = false;
    order.cancelled = false;
    
    state_.orders.push_back(order);
    state_.next_order_id++;
}

void RequisitionManager::complete_requisition(EntityId order_id, EntityId produced_unit_id) {
    for (auto& order : state_.orders) {
        if (order.order_id == order_id) {
            order.completed = true;
            order.in_progress = false;
            order.produced_unit_id = produced_unit_id;
            return;
        }
    }
}

void RequisitionManager::cancel_requisition(EntityId order_id) {
    for (auto& order : state_.orders) {
        if (order.order_id == order_id) {
            order.cancelled = true;
            if (!order.completed) {
                order.in_progress = false;
            }
            return;
        }
    }
}

bool RequisitionManager::validate_destination(Simulation& simulation, FactionId faction_id, UnitType unit_type) const {
    const auto& prototypes = get_unit_prototypes();
    auto proto_it = prototypes.find(unit_type);
    if (proto_it == prototypes.end()) {
        return false;
    }
    
    const auto& proto = proto_it->second;
    
    if (proto.is_aircraft && proto.requires_runway) {
        return simulation.territorial_control_manager().has_active_installation(faction_id, InstallationType::AIRFIELD) ||
               simulation.territorial_control_manager().has_active_installation(faction_id, InstallationType::NAVAL_BASE);
    }
    
    return true;
}

void RequisitionManager::update(ProductionManager& production_manager, Simulation& simulation) {
    for (auto& order : state_.orders) {
        if (!order.in_progress && !order.completed && !order.cancelled) {
            if (!validate_destination(simulation, order.faction_id, order.unit_type)) {
                order.cancelled = true;
                continue;
            }
            
            order.tick_ordered = order.tick_ordered ? order.tick_ordered : simulation.simulation_tick();
            order.in_progress = true;
            order.tick_estimated_completion = order.tick_ordered + production_manager.get_build_ticks(order.unit_type);
        }
    }
}

void RequisitionManager::reset() {
    state_.orders.clear();
    state_.next_order_id = 0;
}

} // namespace rts
