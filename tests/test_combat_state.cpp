#include <type_traits>
#include <utility>
#include <stdexcept>
#include <vector>

#include "shells.hpp"
#include "support/combat_rig.hpp"
#include "combat/combat_state.hpp"
#include "combat/projectile_state.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

std::vector<uint8_t> combat_bytes(const CombatState& state) {
    mow::sim::ByteWriter out;
    write_combat_state(out, state);
    return out.data();
}

std::vector<uint8_t> projectile_bytes(const ProjectileState& state) {
    mow::sim::ByteWriter out;
    write_projectile_state(out, state);
    return out.data();
}

CombatState sample_combat() {
    CombatState state;
    state.pending_fire[40] = FireSolution{7, fx(1.5f), fx(-2.5f), fx(300.0f), fx_amount(55.0f),
                                          fx(4.0f), fx(0.25f), true};
    state.pending_fire[3] = FireSolution{9, Fixed(), Fixed::from_int(8), Fixed::from_int(120), fx_amount(10.0f),
                                         Fixed(), Fixed(), false};
    state.explicit_attack_targets = {40, 12};
    state.damaged_entities = {7, 9};
    return state;
}

ProjectileState sample_projectiles() {
    ProjectileState state;
    state.max_projectiles = 64;
    state.total_spawned = 5;
    Projectile a{};
    a.id = 0; a.x = Fixed::from_int(1); a.y = Fixed::from_int(2); a.vel_x = Fixed::from_int(3); a.vel_y = Fixed::from_int(4);
    a.speed = Fixed::from_int(5); a.damage = fx_amount(6.0f);
    a.aoe_radius = Fixed::from_int(7); a.age_ticks = 10; a.lifetime_ticks = 61; a.active = true;
    a.faction_id = FactionId::MASS_WARFARE; a.hits_air = true;
    Projectile b = a;
    b.id = 1; b.active = false; b.faction_id = FactionId::ELITE_PRECISION; b.hits_ground = false;
    state.projectiles = {a, b};
    return state;
}
}  // namespace

TEST(combat_state_round_trips_byte_for_byte) {
    const auto written = combat_bytes(sample_combat());
    CombatState restored;
    mow::sim::ByteReader reader(written);
    check(read_combat_state(reader, restored), "a buffer we wrote reads back");
    check(reader.remaining() == 0, "the whole buffer is consumed");
    check(combat_bytes(restored) == written, "writing the restored state gives the same bytes");
    check(restored.pending_fire.at(40).target_id == 7 && restored.pending_fire.at(40).valid, "a pending shot survives");
    check(restored.explicit_attack_targets.count(12) == 1, "an explicit attack order survives");
}

TEST(projectile_state_round_trips_byte_for_byte) {
    const auto written = projectile_bytes(sample_projectiles());
    ProjectileState restored;
    mow::sim::ByteReader reader(written);
    check(read_projectile_state(reader, restored), "a buffer we wrote reads back");
    check(reader.remaining() == 0, "the whole buffer is consumed");
    check(projectile_bytes(restored) == written, "writing the restored state gives the same bytes");
    check(restored.projectiles.size() == 2 && restored.projectiles[1].faction_id == FactionId::ELITE_PRECISION &&
          !restored.projectiles[1].hits_ground, "shells keep their order and fields");
    check(restored.total_spawned == 5 && restored.max_projectiles == 64, "counters survive");
}

TEST(combat_and_projectile_state_refuse_short_and_hostile_buffers) {
    const auto combat = combat_bytes(sample_combat());
    const auto shells = projectile_bytes(sample_projectiles());
    for (const size_t keep : {size_t{0}, size_t{3}, combat.size() - 1}) {
        std::vector<uint8_t> cut(combat.begin(), combat.begin() + static_cast<std::ptrdiff_t>(keep));
        CombatState state;
        mow::sim::ByteReader reader(cut);
        check(!read_combat_state(reader, state), "a truncated combat buffer is refused");
    }
    for (const size_t keep : {size_t{0}, size_t{9}, shells.size() - 1}) {
        std::vector<uint8_t> cut(shells.begin(), shells.begin() + static_cast<std::ptrdiff_t>(keep));
        ProjectileState state;
        mow::sim::ByteReader reader(cut);
        check(!read_projectile_state(reader, state), "a truncated projectile buffer is refused");
    }
    std::vector<uint8_t> hostile{0xFF, 0xFF, 0xFF, 0xFF};
    CombatState combat_state;
    mow::sim::ByteReader reader(hostile);
    check(!read_combat_state(reader, combat_state), "an absurd shot count is refused");
}

TEST(combat_state_does_not_depend_on_insertion_order_and_iterates_ascending) {
    CombatState forward, backward;
    for (const EntityId id : {1u, 2u, 3u, 4u}) {
        forward.pending_fire[id * 100] = FireSolution{id, {}, {}, {}, fx_amount(0), {}, {}, true};
        forward.explicit_attack_targets.insert(id);
    }
    for (const EntityId id : {4u, 3u, 2u, 1u}) {
        backward.pending_fire[id * 100] = FireSolution{id, {}, {}, {}, fx_amount(0), {}, {}, true};
        backward.explicit_attack_targets.insert(id);
    }
    check(combat_bytes(forward) == combat_bytes(backward), "insertion order is not part of the state");
    std::vector<EntityId> seen;
    for (const auto& entry : forward.pending_fire) seen.push_back(entry.first);
    check((seen == std::vector<EntityId>{100, 200, 300, 400}), "iteration is in ascending id order");
}

TEST(every_combat_field_is_covered_by_the_bytes) {
    const auto reference = combat_bytes(sample_combat());
    const auto changed = [&](auto mutate) {
        auto state = sample_combat();
        mutate(state);
        return combat_bytes(state) != reference;
    };
    check(!changed([](CombatState&) {}), "an untouched copy matches");
    check(changed([](CombatState& s) { s.pending_fire.at(40).damage += fx_amount(1.0f); }), "shot damage");
    check(changed([](CombatState& s) { s.pending_fire.at(40).target_id = 8; }), "shot target");
    check(changed([](CombatState& s) { s.pending_fire.at(3).valid = true; }), "shot validity");
    check(changed([](CombatState& s) { s.pending_fire.erase(3); }), "a shot being gone");
    check(changed([](CombatState& s) { s.explicit_attack_targets.erase(12); }), "an attack order");
    check(changed([](CombatState& s) { s.damaged_entities.push_back(1); }), "damaged entities");

    const auto shell_reference = projectile_bytes(sample_projectiles());
    const auto shell_changed = [&](auto mutate) {
        auto state = sample_projectiles();
        mutate(state);
        return projectile_bytes(state) != shell_reference;
    };
    check(shell_changed([](ProjectileState& s) { s.projectiles[0].x += Fixed::from_ratio(1, 2); }), "shell position");
    check(shell_changed([](ProjectileState& s) { s.projectiles[0].age_ticks += 10; }), "shell age");
    check(shell_changed([](ProjectileState& s) { s.projectiles[1].active = true; }), "shell active flag");
    check(shell_changed([](ProjectileState& s) { s.projectiles[0].hits_air = false; }), "shell targeting");
    check(shell_changed([](ProjectileState& s) { s.projectiles[0].max_target_altitude += Fixed::one(); }), "shell ceiling");
    check(shell_changed([](ProjectileState& s) { s.total_spawned += 1; }), "spawn counter");
    check(shell_changed([](ProjectileState& s) { std::swap(s.projectiles[0], s.projectiles[1]); }), "shell order");
}

TEST(a_shell_in_flight_changes_the_full_simulation_hash) {
    Simulation quiet, firing;
    for (Simulation* simulation : {&quiet, &firing}) {
        simulation->start();
        test_access(*simulation).enable_ai(false);
    }
    check(quiet.full_state_hash() == firing.full_state_hash(), "two fresh matches agree");
    fire_shell(test_access(firing).combat_manager().projectile_manager(), 0.0f, 0.0f, 1.0f, 0.0f, 50.0f, fx_amount(10.0f), 0.0f, 5.0f, FactionId::MASS_WARFARE);
    check(quiet.full_state_hash() != firing.full_state_hash(), "a shell in flight is part of the state");
    test_access(firing).component_manager().add_component(1, AttackOrder{});
    const auto with_order = firing.full_state_hash();
    test_access(firing).component_manager().remove_component<AttackOrder>(1);
    check(with_order != firing.full_state_hash(), "so is an attack order");
}

// A rig made for one expression (test_access(sim).combat_manager()) dies with it. What it hands
// out must not be a reference into it: three tests once held one, which MSVC happened to survive
// and GCC crashed on.
static_assert(!std::is_reference_v<decltype(std::declval<rts::CombatRig&&>().projectile_manager())>,
              "a temporary combat rig hands out a reference into itself");
static_assert(!std::is_reference_v<decltype(rts::test_access(std::declval<rts::Simulation&>())
                                                .combat_manager()
                                                .projectile_manager())>,
              "the seam's combat rig hands out a reference into itself");
