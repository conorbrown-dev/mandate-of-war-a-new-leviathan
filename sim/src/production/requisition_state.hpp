#pragma once
// The requisition orders, as plain data: a world resource (simulation/world.hpp).

#include <cstdint>
#include <vector>

#include "ecs/components/factions.hpp"
#include "ecs/components/production.hpp"
#include "ecs/entity.hpp"
#include "simulation/number_types.hpp"

namespace rts {

struct RequisitionOrder {
    EntityId order_id;
    UnitType unit_type;
    FactionId faction_id;
    Fixed destination_x;
    Fixed destination_y;
    EntityId destination_entity_id;
    EntityId produced_unit_id;
    uint32_t tick_ordered = 0;
    uint32_t tick_estimated_completion = 0;
    bool in_progress = false;
    bool completed = false;
    bool cancelled = false;
};

// In the order they were asked for, which is the order they are taken up in.
struct RequisitionState {
    std::vector<RequisitionOrder> orders;
    EntityId next_order_id = 0;
};

}  // namespace rts
