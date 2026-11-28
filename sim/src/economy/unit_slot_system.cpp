#include "economy/unit_slot_system.hpp"

#include "transport/transport_rules.hpp"
#include "units/unit_roster.hpp"

namespace rts::economy {

void unit_slot_system(const UnitSlotWorld& w) {
     units::refresh_unit_counts(w.roster, w.components, w.entities);
     for (size_t index = 0; index < kSideCount; ++index) {
         const auto faction = static_cast<FactionId>(index);
         // An inbound delivery was paid for, so production must leave it a slot.
         const int reserved = (w.reinforcement.state() == ReinforcementDeliveryState::INCOMING &&
             w.reinforcement.owner() == faction ? 1 : 0) + transport::inbound_unit_count(w.transport, faction);
         w.production.set_unit_slots(faction, units::unit_cap(w.roster) - w.roster.counts[index] - reserved);
     }
}

}  // namespace rts::economy
