#pragma once
// Economy: the stores sides spend from, and which line is whose.

#include "ecs/components/factions.hpp"
#include "ecs/components/production.hpp"
#include "ecs/entity.hpp"
#include "production/production_state.hpp"
#include "simulation/number_types.hpp"

namespace rts::economy {

void add_storage(ProductionState& state, EntityId storage_id, const Storage& storage);
// A store whose tactical block (materials, fuel, power) is kept as given; add_storage builds it
// from the legacy metal and energy fields instead. Refused for a negative capacity.
bool add_tactical_storage(ProductionState& state, EntityId storage_id, const Storage& storage);
const TacticalResources* tactical_resources(const ProductionState& state, EntityId storage_id);
TacticalResources* tactical_resources(ProductionState& state, EntityId storage_id);
bool set_tactical_power(ProductionState& state, EntityId storage_id, Amount generation_mw, Amount demand_mw);
void update_storage(ProductionState& state, EntityId storage_id, Amount metal, Amount energy);
void add_production_line(ProductionState& state, EntityId line_id, const ProductionLine& line);
void add_faction_production_line(ProductionState& state, FactionId faction_id, EntityId line_id);

}  // namespace rts::economy
