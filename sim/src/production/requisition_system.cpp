#include "territory/installations.hpp"
#include "production/requisition_system.hpp"

#include "production/queue_orders.hpp"
#include "simulation/number_types.hpp"

namespace rts::construction {

namespace {

bool destination_is_valid(const TerritoryState& territory, FactionId faction_id, UnitType unit_type) {
    const auto& prototypes = get_unit_prototypes();
    auto proto_it = prototypes.find(unit_type);
    if (proto_it == prototypes.end()) {
        return false;
    }
    
    const auto& proto = proto_it->second;
    
    if (proto.is_aircraft && proto.requires_runway) {
        return territory::has_active_installation(territory, faction_id, InstallationType::AIRFIELD) ||
               territory::has_active_installation(territory, faction_id, InstallationType::NAVAL_BASE);
    }
    
    return true;
}

}  // namespace

void add_requisition_order(RequisitionState& state, FactionId faction_id, UnitType unit_type, Fixed destination_x, Fixed destination_y, EntityId destination_entity_id) {
    RequisitionOrder order;
    order.order_id = state.next_order_id;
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
    
    state.orders.push_back(order);
    state.next_order_id++;
}

void requisition_system(RequisitionState& state, const TerritoryState& territory, uint32_t tick) {
    for (auto& order : state.orders) {
        if (!order.in_progress && !order.completed && !order.cancelled) {
            if (!destination_is_valid(territory, order.faction_id, order.unit_type)) {
                order.cancelled = true;
                continue;
            }
            
            order.tick_ordered = order.tick_ordered ? order.tick_ordered : tick;
            order.in_progress = true;
            order.tick_estimated_completion = order.tick_ordered + construction::unit_build_ticks(order.unit_type);
        }
    }
}

}  // namespace rts::construction
