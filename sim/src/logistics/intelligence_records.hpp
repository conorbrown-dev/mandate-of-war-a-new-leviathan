#pragma once
// Logistics: each observing side's last-known record of an enemy unit. A record in sight is a
// component of the unit; one whose unit has gone is kept in the logistics state.

#include <cstdint>
#include <vector>

#include "ecs/component_manager.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/intelligence.hpp"
#include "logistics/logistics_world.hpp"
#include "simulation/number_types.hpp"

namespace rts::air {

// `observer`: whose record it is.
void update_intelligence(const LogisticsWorld& w, EntityId entity_id, Fixed x, Fixed y, std::uint32_t tick,
                         FactionId observer = FactionId::ELITE_PRECISION);
Intelligence* find_intelligence(const LogisticsWorld& w, EntityId entity_id);
const Intelligence* find_intelligence(const ComponentManager& components, const LogisticsState& state, EntityId entity_id);
// The unit has gone: its record is remembered, out of sight.
void archive_intelligence(const LogisticsWorld& w, EntityId entity_id);
// Every record, live and remembered, ascending by id.
std::vector<Intelligence> intelligence_snapshot(const ComponentManager& components, const LogisticsState& state);
void clear_intelligence_memory(LogisticsState& state, EntityId entity_id);

}  // namespace rts::air
