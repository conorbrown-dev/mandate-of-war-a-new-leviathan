#pragma once

#include <vector>

#include "simulation/coord.hpp"
#include "ecs/entity.hpp"
#include "ecs/components/production.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/territorial_control.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

class ProductionManager;
class Simulation;

struct RequisitionOrder {
    EntityId order_id;
    UnitType unit_type;
    FactionId faction_id;
    Coord destination_x;
    Coord destination_y;
    EntityId destination_entity_id;
    EntityId produced_unit_id;
    uint32_t tick_ordered = 0;
    uint32_t tick_estimated_completion = 0;
    bool in_progress = false;
    bool completed = false;
    bool cancelled = false;
};

class RequisitionManager {
public:
    // Every field that can change what happens next, in a fixed order, for the
    // full-state hash and save files. See src/simulation/manager_state.cpp.
    void write(mow::sim::ByteWriter& out) const;
    // The mirror of write(): replaces this state from bytes. False (state unspecified, the
    // caller discards it) when the buffer is short or names something that cannot exist.
    bool read(mow::sim::ByteReader& in);

    RequisitionManager() = default;
    
    void add_requisition_order(FactionId faction_id, UnitType unit_type, Coord destination_x, Coord destination_y, EntityId destination_entity_id);
    void complete_requisition(EntityId order_id, EntityId produced_unit_id);
    void cancel_requisition(EntityId order_id);
    
    void update(ProductionManager& production_manager, Simulation& simulation);
    
    std::vector<RequisitionOrder>& orders() { return orders_; }
    const std::vector<RequisitionOrder>& orders() const { return orders_; }
    
    void clear_completed() { orders_.clear(); }
    void reset();

private:
    bool validate_destination(Simulation& simulation, FactionId faction_id, UnitType unit_type, Coord destination_x, Coord destination_y) const;
    
    std::vector<RequisitionOrder> orders_;
    
    EntityId next_order_id_ = 0;
};

} // namespace rts
