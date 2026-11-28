#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <vector>

#include "simulation/number_types.hpp"
#include "ecs/components/combat_orders.hpp"
#include "ecs/entity.hpp"
#include "mow/sim/bytes.hpp"

namespace rts {

class ComponentManager;

// The combat section of a save, as plain data: combat's per-entity tables, which in a match are the
// PendingFire and AttackOrder components, and the list of the damaged. Ordered containers, so they
// are written in ascending id order.
struct CombatState {
    // Shooter id to the shot it is lining up.
    std::map<EntityId, FireSolution> pending_fire;
    // Shooters ordered to attack one specific target.
    std::set<EntityId> explicit_attack_targets;
    std::vector<EntityId> damaged_entities;
};

// The section as a match's components hold it.
CombatState collect_combat_state(const ComponentManager& components, const std::vector<EntityId>& damaged_entities);
// Gives the section to the components it came from.
void place_combat_state(CombatState&& state, ComponentManager& components, std::vector<EntityId>& damaged_entities);

void write_combat_state(mow::sim::ByteWriter& out, const CombatState& state);
bool read_combat_state(mow::sim::ByteReader& in, CombatState& state);

} // namespace rts
