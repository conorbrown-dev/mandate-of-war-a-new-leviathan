#pragma once
// Production: system "requisition" and the order it works on.

#include <cstdint>

#include "ecs/components/factions.hpp"
#include "ecs/components/territorial_control.hpp"
#include "ecs/entity.hpp"
#include "production/requisition_state.hpp"
#include "simulation/number_types.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

namespace construction {

void add_requisition_order(RequisitionState& state, FactionId faction, UnitType unit_type, Fixed destination_x,
                           Fixed destination_y, EntityId destination_entity);

// Takes up the new orders: one for a runway aircraft is cancelled without an airfield or a naval
// base of its side. `tick` is the match's clock.
void requisition_system(RequisitionState& state, const TerritorialControlManager& territory, std::uint32_t tick);

}  // namespace construction

// Every field of the requisitions that can change what happens next, in a fixed order, for the
// full-state hash and save files (simulation/manager_state.cpp). Reading returns false (state
// unspecified, the caller discards it) when the buffer is short or names what cannot exist.
void write_requisitions(mow::sim::ByteWriter& out, const RequisitionState& state);
bool read_requisitions(mow::sim::ByteReader& in, RequisitionState& state);

}  // namespace rts
