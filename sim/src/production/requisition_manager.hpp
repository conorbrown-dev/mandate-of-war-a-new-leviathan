#pragma once

#include <memory>
#include <vector>

#include "simulation/number_types.hpp"
#include "production/requisition_state.hpp"
#include "ecs/entity.hpp"
#include "ecs/components/production.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/territorial_control.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

class ProductionManager;
class TerritorialControlManager;

class RequisitionManager {
public:
    // Every field that can change what happens next, in a fixed order, for the
    // full-state hash and save files. See src/simulation/manager_state.cpp.
    void write(mow::sim::ByteWriter& out) const;
    // The mirror of write(): replaces this state from bytes. False (state unspecified, the
    // caller discards it) when the buffer is short or names something that cannot exist.
    bool read(mow::sim::ByteReader& in);

    RequisitionManager() : own_(std::make_unique<RequisitionState>()), state_(*own_) {}
    explicit RequisitionManager(RequisitionState& state) : state_(state) {}
    
    void add_requisition_order(FactionId faction_id, UnitType unit_type, Fixed destination_x, Fixed destination_y, EntityId destination_entity_id);
    void complete_requisition(EntityId order_id, EntityId produced_unit_id);
    void cancel_requisition(EntityId order_id);
    
    // Takes up the new orders: one for a runway aircraft is cancelled without an airfield or a naval
    // base of its side. `tick` is the match's clock.
    void update(const ProductionManager& production_manager, const TerritorialControlManager& territory, uint32_t tick);
    
    std::vector<RequisitionOrder>& orders() { return state_.orders; }
    const std::vector<RequisitionOrder>& orders() const { return state_.orders; }
    
    void clear_completed() { state_.orders.clear(); }
    void reset();

private:
    static bool validate_destination(const TerritorialControlManager& territory, FactionId faction_id, UnitType unit_type);
    
    // Its own state when it is made by itself (as tests do); a match's is in MatchWorld.
    std::unique_ptr<RequisitionState> own_;
    RequisitionState& state_;
};

} // namespace rts
