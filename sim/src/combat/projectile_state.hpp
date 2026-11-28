#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "simulation/coord.hpp"
#include "ecs/entity.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/weapon.hpp"
#include "mow/sim/bytes.hpp"

namespace rts {

struct Projectile {
    EntityId id;
    Coord x;
    Coord y;
    Coord vel_x;
    Coord vel_y;
    Coord speed;
    Amount damage;
    Coord aoe_radius;
    // Whole ticks flown, and the tick of its flight on which it expires (S18).
    uint32_t age_ticks;
    uint32_t lifetime_ticks;
    bool active;
    FactionId faction_id;
    bool hits_ground = true;
    bool hits_air = false;
    // Targets flying above this altitude, in metres, are out of reach.
    Coord max_target_altitude = to_coord(DEFAULT_WEAPON_CEILING_METERS);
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
