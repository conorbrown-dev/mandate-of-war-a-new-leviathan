#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "ecs/entity.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/weapon.hpp"
#include "mow/sim/bytes.hpp"

namespace rts {

struct Projectile {
    EntityId id;
    float x;
    float y;
    float vel_x;
    float vel_y;
    float speed;
    float damage;
    float aoe_radius;
    float time_alive;
    float max_lifetime;
    bool active;
    FactionId faction_id;
    bool hits_ground = true;
    bool hits_air = false;
    // Targets flying above this altitude, in metres, are out of reach.
    float max_target_altitude = DEFAULT_WEAPON_CEILING_METERS;
};

// Shells in flight, as plain data. A world resource: ProjectileManager is the
// system that moves them and keeps nothing else.
struct ProjectileState {
    std::vector<Projectile> projectiles;
    size_t max_projectiles = 1000;
    size_t total_spawned = 0;
};

void write_projectile_state(mow::sim::ByteWriter& out, const ProjectileState& state);
bool read_projectile_state(mow::sim::ByteReader& in, ProjectileState& state);

} // namespace rts
