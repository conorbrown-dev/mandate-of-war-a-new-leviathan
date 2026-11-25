#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <vector>

#include "ecs/entity.hpp"
#include "mow/sim/bytes.hpp"

namespace rts {

struct FireSolution {
    EntityId target_id;
    float aim_x;
    float aim_y;
    float projectile_speed;
    float damage;
    float aoe_radius;
    float lead_bias;
    bool valid;
};

// What combat remembers between ticks. Ordered containers, so iterating them
// visits ids in ascending order on every machine. The target index CombatManager
// builds for a fire pass is derived from components each tick and is not state.
struct CombatState {
    // Shooter id to the shot it is lining up.
    std::map<EntityId, FireSolution> pending_fire;
    // Shooters ordered to attack one specific target.
    std::set<EntityId> explicit_attack_targets;
    std::vector<EntityId> damaged_entities;
};

void write_combat_state(mow::sim::ByteWriter& out, const CombatState& state);
bool read_combat_state(mow::sim::ByteReader& in, CombatState& state);

} // namespace rts
