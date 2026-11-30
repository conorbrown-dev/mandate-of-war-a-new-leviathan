#pragma once
// Production: what may be queued on a line, what it costs and when it is paid. The rules take the
// production state; the tick that builds what is queued is production_system.

#include <cstdint>

#include "ecs/components/factions.hpp"
#include "ecs/components/production.hpp"
#include "ecs/entity.hpp"
#include "production/production_state.hpp"
#include "simulation/legacy_single.hpp"
#include "simulation/number_types.hpp"

namespace rts {

// How many ticks of work a job of this many seconds takes, as the old single-precision progress bar
// counted them: 0.05 / seconds added each tick until within 0.0001 of whole. For every time in the
// data that is exactly twenty ticks a second; for a computed or odd time it need not be (451.2
// ticks' worth is done in 452). 0 for a time that is not above nothing: such a job never advances.
// Above an hour the old sum is not reproduced, and the job takes the whole ticks in the time.
std::uint32_t build_ticks(legacy::Single seconds);

namespace construction {

// A side's line, and the store it spends from (which need not share the line's id).
EntityId faction_line(const ProductionState& state, FactionId faction);
EntityId faction_storage(const ProductionState& state, FactionId faction);

// A unit's price with its side's discount or surcharge, and its build time; 0 for an unknown type.
Amount unit_metal_cost(FactionId faction, UnitType type);
std::uint32_t unit_build_ticks(UnitType type);

void add_to_queue(ProductionState& state, EntityId line, const ConstructionQueueEntry& entry);
// Takes Materials from the side's store, or nothing and false. Power is not spent: `energy` is
// accepted and ignored.
bool deduct_faction_resources(ProductionState& state, FactionId faction, Amount metal, Amount energy);

// The orders that reserve or schedule a cost. Each `queue_` asks its `can_` first.
bool can_queue_unit(const ProductionState& state, EntityId line, FactionId faction, UnitType type);
bool queue_unit(ProductionState& state, EntityId line, FactionId faction, UnitType type, Fixed x = Fixed(),
                Fixed y = Fixed());
bool can_queue_structure(const ProductionState& state, EntityId line, FactionId faction, std::uint8_t structure_type,
                         Amount earthworks_material = Amount(), Amount earthworks_fuel = Amount(),
                         int earthworks_jobs = 0);
void queue_earthworks(ProductionState& state, EntityId line, FactionId faction, std::uint8_t graded_structure,
                      Fixed x, Fixed y, Amount material, Amount fuel, legacy::Single seconds);
bool queue_structure(ProductionState& state, EntityId line, FactionId faction, std::uint8_t structure_type,
                     Fixed x = Fixed(), Fixed y = Fixed());
bool can_queue_requisition(const ProductionState& state, EntityId line, FactionId faction, UnitType type, Fixed x,
                           Fixed y);
bool queue_requisition(ProductionState& state, EntityId line, FactionId faction, UnitType type, Fixed x, Fixed y);

}  // namespace construction
}  // namespace rts
