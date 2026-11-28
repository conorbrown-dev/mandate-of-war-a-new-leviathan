#include "combat/combat_state.hpp"

#include <cstring>

#include "combat/projectile_state.hpp"

namespace rts {

namespace {

using mow::sim::ByteReader;
using mow::sim::ByteWriter;

void put_f32(ByteWriter& out, float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    out.u32(bits);
}

float get_f32(ByteReader& in) {
    const uint32_t bits = in.u32();
    float v = 0.0f;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
}

void put_fixed(ByteWriter& out, Fixed value) { out.i64(value.raw()); }
Fixed get_fixed(ByteReader& in) { return Fixed::from_raw(in.i64()); }
void put_amount(ByteWriter& out, Amount value) { out.i64(value.raw()); }
Amount get_amount(ByteReader& in) { return Amount::from_raw(in.i64()); }

// A count read from a file may not claim more elements than bytes remain.
bool plausible_count(const ByteReader& in, uint64_t count, size_t min_bytes_each) {
    return in.ok() && count * min_bytes_each <= in.remaining();
}

} // namespace

void write_combat_state(ByteWriter& out, const CombatState& s) {
    out.u32(static_cast<uint32_t>(s.pending_fire.size()));
    for (const auto& [shooter, shot] : s.pending_fire) {
        out.u32(shooter);
        out.u32(shot.target_id);
        put_fixed(out, shot.aim_x);
        put_fixed(out, shot.aim_y);
        put_fixed(out, shot.projectile_speed);
        put_amount(out, shot.damage);
        put_fixed(out, shot.aoe_radius);
        put_fixed(out, shot.lead_bias);
        out.boolean(shot.valid);
    }
    out.u32(static_cast<uint32_t>(s.explicit_attack_targets.size()));
    for (const EntityId shooter : s.explicit_attack_targets) out.u32(shooter);
    out.u32(static_cast<uint32_t>(s.damaged_entities.size()));
    for (const EntityId entity : s.damaged_entities) out.u32(entity);
}

bool read_combat_state(ByteReader& in, CombatState& s) {
    s = CombatState{};
    const uint32_t shots = in.u32();
    if (!plausible_count(in, shots, 57)) return false;
    for (uint32_t i = 0; i < shots; ++i) {
        const EntityId shooter = in.u32();
        FireSolution shot{};
        shot.target_id = in.u32();
        shot.aim_x = get_fixed(in);
        shot.aim_y = get_fixed(in);
        shot.projectile_speed = get_fixed(in);
        shot.damage = get_amount(in);
        shot.aoe_radius = get_fixed(in);
        shot.lead_bias = get_fixed(in);
        shot.valid = in.boolean();
        s.pending_fire[shooter] = shot;
    }
    const uint32_t targets = in.u32();
    if (!plausible_count(in, targets, 4)) return false;
    for (uint32_t i = 0; i < targets; ++i) s.explicit_attack_targets.insert(in.u32());
    const uint32_t damaged = in.u32();
    if (!plausible_count(in, damaged, 4)) return false;
    for (uint32_t i = 0; i < damaged; ++i) s.damaged_entities.push_back(in.u32());
    return in.ok();
}

void write_projectile_state(ByteWriter& out, const ProjectileState& s) {
    out.u64(s.max_projectiles);
    out.u64(s.total_spawned);
    out.u32(static_cast<uint32_t>(s.projectiles.size()));
    for (const Projectile& p : s.projectiles) {  // spawn order is the state
        out.u32(p.id);
        put_f32(out, p.x); put_f32(out, p.y);
        put_f32(out, p.vel_x); put_f32(out, p.vel_y);
        put_f32(out, p.speed); put_amount(out, p.damage);
        put_f32(out, p.aoe_radius);
        out.u32(p.age_ticks);
        out.u32(p.lifetime_ticks);
        out.boolean(p.active);
        out.u8(static_cast<uint8_t>(p.faction_id));
        out.boolean(p.hits_ground);
        out.boolean(p.hits_air);
        put_f32(out, p.max_target_altitude);
    }
}

bool read_projectile_state(ByteReader& in, ProjectileState& s) {
    s = ProjectileState{};
    s.max_projectiles = static_cast<size_t>(in.u64());
    s.total_spawned = static_cast<size_t>(in.u64());
    const uint32_t count = in.u32();
    if (!plausible_count(in, count, 44)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        Projectile p{};
        p.id = in.u32();
        p.x = get_f32(in); p.y = get_f32(in);
        p.vel_x = get_f32(in); p.vel_y = get_f32(in);
        p.speed = get_f32(in); p.damage = get_amount(in);
        p.aoe_radius = get_f32(in);
        p.age_ticks = in.u32();
        p.lifetime_ticks = in.u32();
        p.active = in.boolean();
        p.faction_id = static_cast<FactionId>(in.u8());
        p.hits_ground = in.boolean();
        p.hits_air = in.boolean();
        p.max_target_altitude = get_f32(in);
        s.projectiles.push_back(p);
    }
    return in.ok();
}

} // namespace rts
