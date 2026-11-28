#include "combat/combat_state.hpp"

#include "combat/projectile_state.hpp"
#include "ecs/component_manager.hpp"

namespace rts {

namespace {

using mow::sim::ByteReader;
using mow::sim::ByteWriter;

void put_fixed(ByteWriter& out, Fixed value) { out.i64(value.raw()); }
Fixed get_fixed(ByteReader& in) { return Fixed::from_raw(in.i64()); }
void put_amount(ByteWriter& out, Amount value) { out.i64(value.raw()); }
Amount get_amount(ByteReader& in) { return Amount::from_raw(in.i64()); }

// A count read from a file may not claim more elements than bytes remain.
bool plausible_count(const ByteReader& in, uint64_t count, size_t min_bytes_each) {
    return in.ok() && count * min_bytes_each <= in.remaining();
}

} // namespace

CombatState collect_combat_state(const ComponentManager& components, const std::vector<EntityId>& damaged_entities) {
    CombatState state;
    for (const EntityId id : components.view<PendingFire>())
        state.pending_fire.emplace_hint(state.pending_fire.end(), id, components.get_component<PendingFire>(id)->shot);
    for (const EntityId id : components.view<AttackOrder>())
        state.explicit_attack_targets.insert(state.explicit_attack_targets.end(), id);
    state.damaged_entities = damaged_entities;
    return state;
}

void place_combat_state(CombatState&& state, ComponentManager& components, std::vector<EntityId>& damaged_entities) {
    for (const auto& [id, shot] : state.pending_fire) components.add_component(id, PendingFire{shot});
    for (const EntityId id : state.explicit_attack_targets) components.add_component(id, AttackOrder{});
    damaged_entities = std::move(state.damaged_entities);
}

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
        if (shooter >= kMostEntityIds) return false;   // tables of components are indexed by id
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
    for (uint32_t i = 0; i < targets; ++i) {
        const EntityId shooter = in.u32();
        if (shooter >= kMostEntityIds) return false;
        s.explicit_attack_targets.insert(shooter);
    }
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
        put_fixed(out, p.x); put_fixed(out, p.y);
        put_fixed(out, p.vel_x); put_fixed(out, p.vel_y);
        put_fixed(out, p.speed); put_amount(out, p.damage);
        put_fixed(out, p.aoe_radius);
        out.u32(p.age_ticks);
        out.u32(p.lifetime_ticks);
        out.boolean(p.active);
        out.u8(static_cast<uint8_t>(p.faction_id));
        out.boolean(p.hits_ground);
        out.boolean(p.hits_air);
        put_fixed(out, p.max_target_altitude);
    }
}

bool read_projectile_state(ByteReader& in, ProjectileState& s) {
    s = ProjectileState{};
    s.max_projectiles = static_cast<size_t>(in.u64());
    s.total_spawned = static_cast<size_t>(in.u64());
    const uint32_t count = in.u32();
    if (!plausible_count(in, count, 80)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        Projectile p{};
        p.id = in.u32();
        p.x = get_fixed(in); p.y = get_fixed(in);
        p.vel_x = get_fixed(in); p.vel_y = get_fixed(in);
        p.speed = get_fixed(in); p.damage = get_amount(in);
        p.aoe_radius = get_fixed(in);
        p.age_ticks = in.u32();
        p.lifetime_ticks = in.u32();
        p.active = in.boolean();
        p.faction_id = static_cast<FactionId>(in.u8());
        if (!names_a_side(p.faction_id)) return false;
        p.hits_ground = in.boolean();
        p.hits_air = in.boolean();
        p.max_target_altitude = get_fixed(in);
        s.projectiles.push_back(p);
    }
    return in.ok();
}

} // namespace rts
