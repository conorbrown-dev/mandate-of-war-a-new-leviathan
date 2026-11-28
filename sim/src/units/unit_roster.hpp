#pragma once
// Units: spawning one, and how many a side holds.

#include "data/balance_rules.hpp"
#include "ecs/component_manager.hpp"
#include "ecs/components/territorial_control.hpp"
#include "ecs/entity.hpp"
#include "production/construction_sites.hpp"
#include "simulation/world_state.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::units {

// What spawning a unit reads and writes.
struct SpawnWorld {
    EntityManager& entities;
    ComponentManager& components;
    SpatialGrid& spatial;
    UnitRoster& roster;
    construction::MapView map;
    TerritorialControlManager& territory;
};

inline int unit_cap(const UnitRoster& roster) {
    return roster.cap_override ? *roster.cap_override : balance_rules().economy.unit_cap_per_player;
}
int unit_count(const UnitRoster& roster, FactionId faction_id);
inline bool at_unit_cap(const UnitRoster& roster, FactionId faction_id) {
    return unit_count(roster, faction_id) >= unit_cap(roster);
}
void refresh_unit_counts(UnitRoster& roster, const ComponentManager& components, const EntityManager& entities);
int create_unit_with_type(const SpawnWorld& w, Fixed x, Fixed y, UnitType unit_type, FactionId faction_id);
bool is_construction_unit(const ComponentManager& components, EntityId entity);
// True for an entity with no health at all.
inline bool is_dead(const ComponentManager& components, EntityId entity) {
    const auto* health = components.get_component<Health>(entity);
    return health ? health->is_dead : true;
}

}  // namespace rts::units
