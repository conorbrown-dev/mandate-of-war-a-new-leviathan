// The ticks combat finishes on, pinned before combat left floating point for good (S24b-3 3A, 3B)
// and unchanged by it: every shipped weapon's reload, the first-shot delay of all 97 id
// remainders, the tick a shell strikes on over a spread of distances, and the rules by which a
// target is chosen. Everything is observed through whole ticks and who was hit, so the pins hold
// whatever number types combat uses inside.

#include <cstdint>
#include <cstdio>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "combat/combat_manager.hpp"
#include "ecs/component_manager.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/weapon.hpp"
#include "simulation/simulation.hpp"
#include "spatial/spatial_grid.hpp"
#include "bridge/session.hpp"
#include "test_framework.hpp"
#include "fx.hpp"

using namespace rts;

namespace {

void check(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error(reason);
}

struct PinnedWeapon {
    const char* key;
    float reload_seconds;   // as the unit data writes it
    uint32_t reload_ticks;  // what a reload takes in play
};

// Every armed unit in data/unit_faction_stats.json.
const PinnedWeapon kArmed[] = {
    {"ELITE_MAIN_BATTLE_TANK", 2.2f, 45},     {"ELITE_LONG_RANGE_ARTILLERY", 6.0f, 120},
    {"ELITE_ANTI_AIR", 1.0f, 20},             {"MASS_SWARM_TANK", 1.0f, 20},
    {"MASS_ASSAULT_VEHICLE", 1.3f, 27},       {"MASS_ANTI_AIR", 0.8f, 16},
    {"INDUSTRIAL_MBT", 1.8f, 37},             {"INDUSTRIAL_MISSILE_PLATFORM", 5.0f, 100},
    {"INDUSTRIAL_ENGINEERING", 1.2f, 25},     {"ELITE_T1_FIGHTER", 1.5f, 31},
    {"ELITE_T1_VTOL", 2.0f, 41},              {"ELITE_PATROL_BOAT", 1.5f, 31},
    {"ELITE_SCOUT_CAR", 1.0f, 20},            {"MASS_SCOUT_BIKE", 1.0f, 20},
    {"MASS_PATROL_BOAT", 1.5f, 31},
    {"INDUSTRIAL_PATROL_BOAT", 1.5f, 31},     {"ELITE_RIFLE_COMPANY", 0.5f, 10},
    {"ELITE_RIFLE_BRIGADE", 0.25f, 6},        {"ELITE_RIFLE_DIVISION", 0.1f, 2},
    {"MASS_RIFLE_COMPANY", 0.5f, 10},         {"MASS_RIFLE_BRIGADE", 0.25f, 6},
    {"MASS_RIFLE_DIVISION", 0.1f, 2},         {"INDUSTRIAL_RIFLE_COMPANY", 0.5f, 10},
    {"INDUSTRIAL_RIFLE_BRIGADE", 0.25f, 6},   {"INDUSTRIAL_RIFLE_DIVISION", 0.1f, 2}};
// The units that never fire: no damage, or nothing they can aim at. Each still carries a weapon
// with a reload time of one second, and so a first-shot delay.
const char* const kUnarmed[] = {"ELITE_AIRLIFTER",   "MASS_AIRLIFTER",   "INDUSTRIAL_AIRLIFTER",
                                "ELITE_CARGO_SHIP",  "MASS_CARGO_SHIP",  "INDUSTRIAL_CARGO_SHIP",
                                "ELITE_RECON_PLANE", "MASS_RECON_PLANE", "ELITE_STRATEGIC_RECON_PLANE"};

UnitType type_of(const char* key) {
    const auto type = unit_type_from_key(key);
    check(type.has_value(), std::string("unit data has ") + key);
    return *type;
}

// The weapon a freshly built unit of this type carries.
Weapon shipped_weapon(const char* key) {
    Simulation s;
    s.start();
    const UnitType type = type_of(key);
    const int id = s.create_unit_with_type(fx(0), fx(0), type, get_unit_prototypes().at(type).faction);
    check(id >= 0, std::string("spawns ") + key);
    const auto* weapon = s.component_manager().get_component<Weapon>(static_cast<EntityId>(id));
    check(weapon != nullptr, "has a weapon component");
    return *weapon;
}

struct Range {
    ComponentManager components;
    SpatialGrid grid{Fixed::from_int(100)};
    CombatManager combat;

    void unit(EntityId id, float x, float y, FactionId side) {
        components.add_component(id, Position{x, y, 0.0f});
        components.add_component(id, Faction{side});
        components.add_component(id, Health{1.0e9f, 1.0e9f});
        grid.insert(id, x, y);
    }
    // A target the weapon can engage: on the ground, or in flight for one that only hits air.
    void target(EntityId id, float x, float y, const Weapon& weapon) {
        unit(id, x, y, FactionId::MASS_WARFARE);
        if (!weapon.hits_ground) {
            Aircraft flying{};
            flying.status = Aircraft::Status::AIRBORNE;
            components.add_component(id, flying);
        }
    }
    void shooter(const Weapon& weapon, float x, float y) {
        unit(1, x, y, FactionId::ELITE_PRECISION);
        Weapon ready = weapon;
        ready.cooldown_ticks = 0;
        components.add_component(1, ready);
    }
    bool struck(EntityId id) {
        const auto* health = components.get_component<Health>(id);
        return health->current < health->max;
    }
    // Which unit the first shot is aimed at: each stands alone, so the first one struck is it.
    EntityId first_struck(const std::vector<EntityId>& ids, int ticks = 61) {
        for (int tick = 0; tick < ticks; ++tick) {
            combat.update(grid, components);
            for (const EntityId id : ids) {
                if (struck(id)) return id;
            }
        }
        return 0;
    }
    size_t shots() { return combat.projectile_manager().total_spawned(); }
};

// The delay before a new unit's first shot as the floating-point code worked it out: part of the
// reload, spread by the unit's id, then counted down 0.05f a tick.
uint32_t old_first_shot_ticks(float reload_seconds, uint32_t id) {
    float left = reload_seconds * (0.25f + 0.75f * static_cast<float>(id % 97u) / 96.0f);
    uint32_t ticks = 0;
    while (left > 0.0f) {
        left = left - 0.05f;
        ++ticks;
    }
    return ticks;
}

// The first update on which the target is struck, counting the one that fires, from 1. Zero when
// it never is. Only the first shot is fired.
int strike_tick(const Weapon& weapon, float ox, float oy, float dx, float dy) {
    Range field;
    field.shooter(weapon, ox, oy);
    field.target(2, ox + dx, oy + dy, weapon);
    for (int tick = 1; tick <= 70; ++tick) {
        field.combat.update(field.grid, field.components);
        if (field.struck(2)) return tick;
        if (tick == 1) {
            if (field.shots() == 0) return -1;
            field.components.remove_component<Weapon>(1);
        }
    }
    return 0;
}

// Distances from just beside the muzzle to the edge of reach, with the ones that sit exactly on a
// tick's boundary for this weapon (the shell moves speed / 20 a tick and strikes within its blast
// radius, at least half a metre) and a millimetre either side of it.
std::vector<float> spread_of_distances(float reach, float step, float blast) {
    std::vector<float> distances{0.25f, 1.0f, 4.0f, 9.0f, 13.0f, 22.5f, 31.0f, reach * 0.5f, reach * 0.75f, reach};
    for (const int steps : {1, 3, 7}) {
        const float edge = blast + step * static_cast<float>(steps);
        for (const float d : {edge - 0.001f, edge, edge + 0.001f}) {
            if (d <= reach) distances.push_back(d);
        }
    }
    return distances;
}

struct ShellCase {
    const char* key;
    float speed, blast, reach;   // as the unit data writes them
};

// One armed unit for each different shell (speed, blast radius, reach) in the data.
const ShellCase kShells[] = {
    {"ELITE_MAIN_BATTLE_TANK", 180.0f, 1.5f, 115.0f},   {"ELITE_LONG_RANGE_ARTILLERY", 120.0f, 7.0f, 195.0f},
    {"ELITE_ANTI_AIR", 200.0f, 1.0f, 100.0f},           {"MASS_SWARM_TANK", 130.0f, 1.0f, 90.0f},
    {"MASS_ASSAULT_VEHICLE", 140.0f, 1.5f, 105.0f},     {"INDUSTRIAL_MISSILE_PLATFORM", 150.0f, 6.0f, 170.0f},
    {"INDUSTRIAL_ENGINEERING", 120.0f, 1.0f, 50.0f},    {"ELITE_T1_FIGHTER", 220.0f, 2.0f, 120.0f},
    {"ELITE_T1_VTOL", 180.0f, 3.0f, 80.0f},             {"ELITE_SCOUT_CAR", 120.0f, 0.0f, 60.0f},
    {"ELITE_RIFLE_DIVISION", 300.0f, 0.0f, 155.0f},     {"MASS_RIFLE_COMPANY", 300.0f, 0.0f, 120.0f}};

// The strike ticks of one weapon over the spread, along x and along a 3-4-5 slope, beside the
// origin and 30 km out (where single precision holds a position to a few millimetres).
std::string strike_table(const ShellCase& shell) {
    const Weapon weapon = shipped_weapon(shell.key);
    const float blast = shell.blast > 0.5f ? shell.blast : 0.5f;
    std::string table;
    const float origins[][2] = {{0.0f, 0.0f}, {23456.5f, 31234.25f}};
    for (const auto& origin : origins) {
        for (const bool sloped : {false, true}) {
            for (const float d : spread_of_distances(shell.reach, shell.speed / 20.0f, blast)) {
                const float dx = sloped ? d * 0.6f : d, dy = sloped ? d * 0.8f : 0.0f;
                if (!table.empty()) table += ' ';
                table += std::to_string(strike_tick(weapon, origin[0], origin[1], dx, dy));
            }
        }
    }
    return table;
}

// A shot led at an aircraft crossing at `speed` m/s, `distance` m away: the update it strikes on.
int lead_strike_tick(const Weapon& weapon, float ox, float oy, float distance, float vx, float vy) {
    Range field;
    field.shooter(weapon, ox, oy);
    field.unit(2, ox + distance, oy, FactionId::MASS_WARFARE);
    Aircraft flying{};
    flying.status = Aircraft::Status::AIRBORNE;
    field.components.add_component(2, flying);
    field.components.add_component(2, Velocity{vx, vy, 0.0f});
    for (int tick = 1; tick <= 70; ++tick) {
        // The shell moves after the target has: as in a match, where movement comes before combat.
        auto* at = field.components.get_component<Position>(2);
        if (tick > 1) {
            at->x += vx * 0.05f;
            at->y += vy * 0.05f;
            field.grid.update(2, at->x, at->y);
        }
        field.combat.update(field.grid, field.components);
        if (field.struck(2)) return tick;
        if (tick == 1) {
            if (field.shots() == 0) return -1;
            field.components.remove_component<Weapon>(1);
        }
    }
    return 0;
}

std::string lead_table() {
    std::string table;
    for (const char* key : {"ELITE_ANTI_AIR", "MASS_ANTI_AIR", "ELITE_T1_FIGHTER"}) {
        const Weapon weapon = shipped_weapon(key);
        for (const float origin : {0.0f, 28000.0f}) {
            for (const float distance : {15.0f, 37.5f, 60.0f, 85.0f, 95.0f}) {
                for (const float across : {0.0f, 33.3f, 75.0f}) {
                    for (const float away : {-61.7f, 0.0f, 48.1f}) {
                        if (!table.empty()) table += ' ';
                        table += std::to_string(lead_strike_tick(weapon, origin, origin, distance, away, across));
                    }
                }
            }
        }
    }
    return table;
}

}  // namespace

TEST(every_shipped_weapon_reloads_in_the_same_number_of_ticks) {
    size_t listed = std::size(kArmed) + std::size(kUnarmed);
    check(get_unit_prototypes().size() == listed, "every unit in the data is listed here");
    for (const auto& pinned : kArmed) {
        const Weapon weapon = shipped_weapon(pinned.key);
        Range field;
        field.shooter(weapon, 0.0f, 0.0f);
        field.target(2, 20.0f, 0.0f, weapon);
        std::vector<uint32_t> fired;
        size_t before = 0;
        for (uint32_t tick = 1; tick <= 3 * pinned.reload_ticks + 1; ++tick) {
            field.combat.update(field.grid, field.components);
            if (field.shots() != before) fired.push_back(tick);
            before = field.shots();
        }
        const uint32_t n = pinned.reload_ticks;
        check(fired == std::vector<uint32_t>({1, 1 + n, 1 + 2 * n, 1 + 3 * n}),
              std::string(pinned.key) + " reloads in " + std::to_string(n) + " ticks");
    }
    for (const char* key : kUnarmed) {
        const Weapon weapon = shipped_weapon(key);
        Range field;
        field.shooter(weapon, 0.0f, 0.0f);
        field.unit(2, 20.0f, 0.0f, FactionId::MASS_WARFARE);
        for (int tick = 0; tick < 130; ++tick) field.combat.update(field.grid, field.components);
        check(field.shots() == 0, std::string(key) + " fires nothing");
    }
}

TEST(every_first_shot_delay_is_the_one_single_precision_gave_for_all_97_id_remainders) {
    // Per shipped reload time, over remainders 0 to 96: the delay at 0, at 48 and at 96, and the
    // sum of all 97. Recorded from the floating-point code.
    std::map<float, std::vector<uint32_t>> seen;
    std::vector<PinnedWeapon> all(std::begin(kArmed), std::end(kArmed));
    for (const char* key : kUnarmed) all.push_back({key, 1.0f, 20});
    for (const auto& pinned : all) {
        const UnitType type = type_of(pinned.key);
        const FactionId side = get_unit_prototypes().at(type).faction;
        Simulation s;
        s.start();
        std::vector<uint32_t> by_remainder(97, 0);
        std::vector<bool> covered(97, false);
        for (int i = 0; i < 97; ++i) {
            const int id = s.create_unit_with_type(fx(0), fx(0), type, side);
            check(id >= 0, std::string("spawns ") + pinned.key);
            const auto* weapon = s.component_manager().get_component<Weapon>(static_cast<EntityId>(id));
            const auto entity = static_cast<uint32_t>(id);
            check(weapon->cooldown_ticks == old_first_shot_ticks(pinned.reload_seconds, entity),
                  std::string(pinned.key) + ": first shot of id " + std::to_string(id) + " waits " +
                      std::to_string(weapon->cooldown_ticks) + " ticks, the old code " +
                      std::to_string(old_first_shot_ticks(pinned.reload_seconds, entity)));
            by_remainder[entity % 97u] = weapon->cooldown_ticks;
            covered[entity % 97u] = true;
        }
        for (const bool one : covered) check(one, "all 97 remainders were spawned");
        const auto previous = seen.find(pinned.reload_seconds);
        if (previous == seen.end()) seen[pinned.reload_seconds] = by_remainder;
        else check(previous->second == by_remainder, "the delay depends on the reload time and the id alone");
    }
    std::string summary;
    for (const auto& [seconds, delays] : seen) {
        uint32_t sum = 0;
        for (const uint32_t d : delays) sum += d;
        summary += std::to_string(delays[0]) + "," + std::to_string(delays[48]) + "," + std::to_string(delays[96]) + "," +
                   std::to_string(sum) + ";";
    }
    check(summary == "1,2,2,161;2,4,6,350;3,7,10,653;5,10,16,1015;6,13,20,1260;"
              "7,15,25,1502;7,17,27,1623;8,19,31,1867;9,23,37,2231;10,26,41,2474;"
              "11,28,45,2716;26,63,100,6112;31,76,120,7325;",
          "the recorded first-shot delays: " + summary);
}

TEST(a_shell_strikes_on_the_same_tick_at_every_distance) {
    const char* const expected[std::size(kShells)] = {
        "1 1 1 1 2 3 4 7 10 13 1 1 2 3 3 4 7 7 8 1 1 1 1 2 3 4 7 10 13 1 1 2 3 3 4 7 8 8 1 1 1 1 2 3 4 7 10 13 1 "
        "1 2 3 3 4 7 7 8 1 1 1 1 3 3 4 7 10 13 1 2 2 4 4 4 8 8 8",
        "1 1 1 1 1 3 4 16 24 32 1 1 2 3 3 4 7 7 8 1 1 1 1 1 3 4 16 24 -1 1 1 2 3 3 4 7 7 8 1 1 1 1 1 3 4 16 24 "
        "32 1 1 2 3 3 4 7 7 8 1 1 1 1 2 3 4 16 24 32 1 2 2 3 3 3 7 0 7",
        "1 1 1 1 2 3 3 5 8 10 1 1 2 3 3 4 7 7 8 1 1 1 1 2 3 4 5 8 10 1 2 2 3 4 4 7 8 8 1 1 1 1 2 3 3 5 8 10 1 1 "
        "2 3 3 4 7 7 8 1 1 1 1 2 3 4 5 8 10 1 2 2 3 4 4 7 8 8",
        "1 1 1 2 2 4 5 7 11 14 1 1 2 3 3 4 7 7 8 1 1 1 2 2 4 5 7 11 14 1 1 2 3 3 4 7 7 8 1 1 1 2 2 4 5 7 11 14 1 "
        "1 2 3 3 4 7 7 8 1 1 1 2 2 4 5 7 11 14 2 2 2 3 4 4 0 8 8",
        "1 1 1 2 2 3 5 8 12 15 1 1 2 3 3 4 7 7 8 1 1 1 2 2 3 5 8 12 15 1 1 2 3 3 4 7 7 8 1 1 1 2 2 3 5 8 12 15 1 "
        "1 2 3 3 4 7 7 8 1 1 1 0 2 4 5 8 12 15 1 0 0 4 4 4 8 8 8",
        "1 1 1 1 1 3 4 11 17 22 1 1 2 3 3 4 7 7 8 1 1 1 1 1 3 4 11 17 -1 1 2 2 3 4 4 7 8 8 1 1 1 1 1 3 4 11 17 "
        "22 1 1 2 3 3 4 7 7 8 1 1 1 1 1 3 4 11 17 22 1 2 2 3 4 4 7 8 8",
        "1 1 1 2 2 4 5 4 7 9 1 1 2 3 3 4 7 7 8 1 1 1 2 2 4 5 4 7 9 1 1 2 3 3 4 7 7 8 1 1 1 2 2 4 5 4 7 9 1 1 2 3 "
        "3 4 7 7 8 1 1 1 2 3 4 5 4 7 9 1 1 2 3 3 4 7 7 7",
        "1 1 1 1 1 2 3 6 8 11 1 1 2 3 3 4 7 7 8 1 1 1 1 1 2 3 6 8 11 1 1 2 3 3 4 7 7 8 1 1 1 1 1 2 3 6 8 11 1 1 "
        "2 3 3 4 7 7 8 1 1 1 1 2 2 3 6 0 11 1 2 2 3 3 3 7 0 7",
        "1 1 1 1 2 3 4 5 7 9 1 1 2 3 3 4 7 7 8 1 1 1 1 2 3 4 5 7 9 1 1 2 3 4 4 7 8 8 1 1 1 1 2 3 4 5 7 9 1 1 2 3 "
        "3 4 7 7 8 1 1 1 1 2 3 4 5 7 9 1 1 2 4 4 4 8 8 8",
        "1 1 1 2 3 4 6 5 8 10 1 1 2 3 3 4 7 7 8 1 1 1 2 3 4 6 5 8 10 1 1 2 3 3 4 7 7 8 1 1 1 2 3 4 6 5 8 10 1 1 "
        "2 3 3 4 7 7 8 1 1 1 2 3 4 6 5 8 10 1 1 2 3 3 4 7 7 7",
        "1 1 1 1 1 2 3 6 8 11 1 1 2 3 3 4 7 7 8 1 1 1 1 1 2 3 6 8 11 1 1 2 3 4 4 7 8 8 1 1 1 1 1 2 3 6 8 11 1 1 "
        "2 3 3 4 7 7 8 1 1 1 1 1 2 3 6 8 11 1 2 2 3 4 4 7 8 8",
        "1 1 1 1 1 2 3 4 6 8 1 1 2 3 3 4 7 7 8 1 1 1 1 1 2 3 4 6 8 1 1 2 3 4 4 7 8 8 1 1 1 1 1 2 3 4 6 8 1 1 2 3 "
        "3 4 7 7 8 1 1 1 1 1 2 3 4 6 8 1 2 2 3 4 4 7 8 8"};
    for (size_t i = 0; i < std::size(kShells); ++i) {
        const std::string table = strike_table(kShells[i]);
        check(expected[i] != nullptr && table == expected[i], std::string(kShells[i].key) + " strikes on: " + table);
    }
}

TEST(a_shot_led_at_an_aircraft_strikes_on_the_same_tick) {
    const std::string table = lead_table();
    check(table == "2 2 2 2 2 3 2 0 3 0 4 5 0 0 6 4 5 0 5 6 8 0 7 9 0 0 0 7 9 11 0 0 12 0 10 13 8 10 13 8 0 13 0 11 0 2 2 2 "
                   "2 3 3 2 0 3 0 4 5 0 0 6 4 5 0 5 6 8 0 7 9 0 0 0 7 9 11 0 0 12 0 10 13 8 10 13 8 0 13 0 11 0 2 2 2 2 2 3 "
                   "2 0 3 0 4 5 0 0 6 4 5 0 5 6 8 0 7 9 0 0 0 7 9 11 0 0 12 0 10 13 8 10 13 8 0 13 0 11 0 2 2 2 2 3 3 2 0 3 "
                   "0 4 5 0 0 6 4 5 0 5 6 8 0 7 9 0 0 0 7 9 11 0 0 12 0 10 13 8 10 13 8 0 13 0 11 0 2 2 2 2 2 2 2 2 3 3 4 4 "
                   "3 4 5 0 0 5 5 6 7 5 6 7 0 0 8 7 8 10 7 8 10 7 9 11 7 9 11 7 9 11 8 10 13 2 2 2 2 2 2 2 2 3 3 4 4 3 4 5 "
                   "0 0 5 5 6 7 5 6 7 0 0 8 7 8 10 7 8 10 7 9 11 7 9 11 7 9 11 8 10 13",
          "led shots strike on: " + table);
}

TEST(of_equally_near_targets_the_lowest_id_is_shot) {
    // The same distance in different directions, at 60 m and at the very edge of reach, beside the
    // origin and 30 km out, with the lowest id in each place in turn.
    const Weapon weapon = shipped_weapon("MASS_SWARM_TANK");   // reach 90 m
    const float spots[][2] = {{36.0f, 48.0f}, {-60.0f, 0.0f}, {0.0f, -60.0f}, {48.0f, -36.0f}};
    const float edge[][2] = {{54.0f, 72.0f}, {-90.0f, 0.0f}, {0.0f, -90.0f}, {72.0f, -54.0f}};
    for (const auto* ring : {spots, edge}) {
        for (const float origin : {0.0f, 30000.0f}) {
            for (int lowest = 0; lowest < 4; ++lowest) {
                Range field;
                field.shooter(weapon, origin, origin);
                std::vector<EntityId> ids;
                for (int spot = 0; spot < 4; ++spot) {
                    const auto id = static_cast<EntityId>(10 + (spot - lowest + 4) % 4);
                    field.target(id, origin + ring[spot][0], origin + ring[spot][1], weapon);
                    ids.push_back(id);
                }
                check(field.first_struck(ids) == 10, "the lowest id of four equally near, spot " + std::to_string(lowest));
            }
        }
    }
}

TEST(a_target_exactly_at_reach_is_in_range_and_one_beyond_it_is_not) {
    const Weapon weapon = shipped_weapon("MASS_SWARM_TANK");   // reach 90 m
    const auto fires = [&](float x, float y, float view) {
        Range field;
        field.shooter(weapon, 0.0f, 0.0f);
        if (view > 0.0f) field.components.add_component(1, UnitData{Fixed::zero(), to_fixed(view)});
        field.target(2, x, y, weapon);
        field.combat.update(field.grid, field.components);
        return field.shots() == 1;
    };
    check(fires(90.0f, 0.0f, 0.0f) && fires(54.0f, 72.0f, 0.0f), "exactly 90 m is in range");
    check(!fires(90.001f, 0.0f, 0.0f) && !fires(54.0f, 72.001f, 0.0f), "a millimetre past it is not");
    // A unit never shoots farther than it can see.
    check(fires(70.0f, 0.0f, 70.0f) && !fires(70.001f, 0.0f, 70.0f), "sight of 70 m limits the 90 m gun");
    check(fires(90.0f, 0.0f, 500.0f) && !fires(90.001f, 0.0f, 500.0f), "longer sight does not lengthen the gun");
}

TEST(a_gun_reaches_a_target_at_its_ceiling_and_not_above_it) {
    const Weapon weapon = shipped_weapon("ELITE_ANTI_AIR");   // ceiling 30,000 m
    const auto fires = [&](float altitude) {
        Range field;
        field.shooter(weapon, 0.0f, 0.0f);
        field.target(2, 50.0f, 0.0f, weapon);
        field.components.add_component(2, UnitData{Fixed::zero(), Fixed::zero(), -1, Fixed::zero(), to_fixed(altitude)});
        field.combat.update(field.grid, field.components);
        return field.shots() == 1;
    };
    check(fires(30000.0f), "a target at the ceiling is reached");
    check(!fires(30001.0f), "one above it is not");
}

TEST(a_unit_whose_position_is_not_a_number_fires_nothing) {
    const Weapon weapon = shipped_weapon("MASS_SWARM_TANK");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    // The target stands where a converted not-a-number would read as: (0, 0).
    Range field;
    field.shooter(weapon, 0.0f, 0.0f);
    field.components.get_component<Position>(1)->x = nan;
    field.components.get_component<Position>(1)->y = nan;
    field.target(2, 20.0f, 0.0f, weapon);
    for (int tick = 0; tick < 30; ++tick) field.combat.update(field.grid, field.components);
    check(field.shots() == 0 && !field.struck(2), "no shot from nowhere");
    // Nor is a shot led at an aircraft whose velocity is not a number.
    Range chase;
    chase.shooter(shipped_weapon("ELITE_ANTI_AIR"), 0.0f, 0.0f);
    chase.target(2, 50.0f, 0.0f, shipped_weapon("ELITE_ANTI_AIR"));
    chase.components.add_component(2, Velocity{nan, 0.0f, 0.0f});
    for (int tick = 0; tick < 30; ++tick) chase.combat.update(chase.grid, chase.components);
    check(chase.shots() == 0, "no shot led at nonsense");
}

namespace {

// A shell's coordinate in metres, whatever type the shell keeps it in.
float metres(float value) { return value; }
float metres(Fixed value) { return to_coord(value); }

// The shell's place after ticks 1, 2, 10, 30 and 60 of a flight that meets nothing, and the
// update on which it expires.
std::string flight_of(const char* key, float ox, float oy, float tx, float ty) {
    const Weapon weapon = shipped_weapon(key);
    Range field;
    field.shooter(weapon, ox, oy);
    field.target(2, ox + tx, oy + ty, weapon);
    std::string flight;
    for (int tick = 1; tick <= 70; ++tick) {
        field.combat.update(field.grid, field.components);
        if (tick == 1) {
            // Take the target and the gun away: the shell flies on alone.
            field.components.remove_component<Weapon>(1);
            field.grid.remove(2);
        }
        const auto& shells = field.combat.projectile_manager().projectiles();
        if (shells.empty()) return flight + "expires " + std::to_string(tick);
        if (tick == 1 || tick == 2 || tick == 10 || tick == 30 || tick == 60) {
            char at[80];
            std::snprintf(at, sizeof(at), "%.9g,%.9g ", static_cast<double>(metres(shells[0].x)),
                          static_cast<double>(metres(shells[0].y)));
            flight += at;
        }
    }
    return flight + "never expires";
}

}  // namespace

TEST(a_shell_flies_the_same_path_and_expires_on_the_same_tick) {
    // To the millimetre: which tick a shell strikes on can turn on it.
    const std::string flights =
        flight_of("MASS_RIFLE_COMPANY", 23456.5f, 31234.25f, 41.3f, 97.9f) + "; " +
        flight_of("ELITE_MAIN_BATTLE_TANK", 23456.5f, 31234.25f, -87.1f, 33.7f) + "; " +
        flight_of("MASS_SWARM_TANK", 3.0f, -2.0f, 11.7f, 58.9f);
    check(flights == "23462.3301,31248.0703 23468.1602,31261.8906 23514.8008,31372.4531 23631.4023,31648.8594 "
                     "23806.3047,32063.4688 expires 61; "
                     "23448.1055,31237.498 23439.7109,31240.7461 23372.5547,31266.7305 23204.6641,31331.6914 "
                     "22952.8281,31429.1328 expires 61; "
                     "4.26643372,4.3754425 5.53286743,10.750885 15.6643372,61.754425 40.9930115,189.263275 "
                     "78.9860229,380.526245 expires 61",
          "shells fly: " + flights);
}

TEST(defending_a_spot_stands_30_metres_off_it_toward_the_nearest_enemy_within_80) {
    // The destination `defender` is given when told to defend (x, y) with these enemies about.
    const auto defend = [](float x, float y, const std::vector<std::pair<float, float>>& enemies) {
        Simulation s;
        s.start();
        const EntityId defender = s.create_unit(fx(x - 200.0f), fx(y)).id;
        for (const auto& [ex, ey] : enemies) {
            check(s.create_unit_with_type(fx(x + ex), fx(y + ey), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE) >= 0, "enemy");
        }
        s.defend_area(defender, fx(x), fx(y));
        return fl(s.get_unit_waypoints(defender));
    };
    using Path = std::vector<std::pair<float, float>>;
    // Both spots are on the 320 m square an unconfigured match can drive over.
    for (const float at : {0.0f, -70.0f}) {
        const float x = at + 10.25f, y = at + 20.5f;
        check(defend(x, y, {}) == Path{{x, y}}, "with nobody about it goes to the spot");
        check(defend(x, y, {{80.0f, 0.0f}}) == Path{{x, y}}, "an enemy exactly 80 m off is not near");
        check(defend(x, y, {{48.0f, 64.0f}}) == Path{{x, y}}, "nor one 80 m off at a slope");
        check(defend(x, y, {{79.75f, 0.0f}}) == Path{{x + 30.0f, y}}, "just inside, it is");
        check(defend(x, y, {{30.0f, 40.0f}}) == Path{{x + 18.0f, y + 24.0f}}, "30 m toward it");
        check(defend(x, y, {{60.0f, 0.0f}, {0.0f, -40.0f}}) == Path{{x, y - 30.0f}}, "the nearer of two");
        check(defend(x, y, {{50.0f, 0.0f}, {0.0f, 50.0f}}) == Path{{x + 30.0f, y}}, "of two equally near, the lower id");
        check(defend(x, y, {{0.0f, 50.0f}, {50.0f, 0.0f}}) == Path{{x, y + 30.0f}}, "of two equally near, the lower id");
        check(defend(x, y, {{0.0f, 0.0f}}).empty(), "an enemy on the spot itself: it only stops");
    }
    // A spot with digits below the fixed-point step goes on as the order carries it, to the nearest 1/65536.
    check(defend(12.3456f, -7.89123f, {}) == Path{{to_coord(fx(12.3456f)), to_coord(fx(-7.89123f))}},
          "the spot is the order's own");
}

TEST(without_fog_a_side_sees_exactly_as_far_as_its_units_look) {
    for (const float at : {0.0f, 30000.0f}) {
        // A plain unit has no sensor of its own and looks as far as its 100 m gun reaches.
        Simulation plain;
        plain.start();
        plain.create_unit(fx(at), fx(at));
        const auto sees = [](const Simulation& s, float x, float y) {
            return s.is_position_visible_to(FactionId::ELITE_PRECISION, fx(x), fx(y));
        };
        check(sees(plain, at + 100.0f, at) && sees(plain, at - 60.0f, at - 80.0f), "to the metre of its reach");
        check(!sees(plain, at + 100.0078125f, at) && !sees(plain, at - 60.0f, at - 80.0078125f), "and no farther");
        // A unit from the data looks as far as its view range: 150 m for this tank.
        Simulation typed;
        typed.start();
        check(typed.create_unit_with_type(fx(at), fx(at), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION) >= 0, "tank");
        check(sees(typed, at + 150.0f, at) && sees(typed, at + 90.0f, at + 120.0f), "150 m is seen");
        check(!sees(typed, at + 150.0078125f, at) && !sees(typed, at + 90.0f, at + 120.0078125f), "beyond it is not");
    }
}

TEST(defending_a_spot_that_is_not_a_number_only_stops_the_unit) {
    // A converted not-a-number reads as zero: an enemy by (0, 0) must not draw the unit there.
    Simulation s;
    s.start();
    const EntityId defender = s.create_unit(fx(-100.0f), fx(0.0f)).id;
    check(s.create_unit_with_type(fx(30.0f), fx(0.0f), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE) >= 0, "enemy");
    // Such an order never gets in: the edge it arrives at queues nothing for it.
    bridge::Session session(s);
    const std::int32_t ids[] = {static_cast<std::int32_t>(defender)};
    const double nan = std::numeric_limits<double>::quiet_NaN();
    check(session.submit_command(0, static_cast<std::uint8_t>(CommandType::DEFEND), ids, nan, nan, 0) == 0, "refused");
    check(session.submit_command(0, static_cast<std::uint8_t>(CommandType::DEFEND), ids, nan, 0.0, 0) == 0, "either way");
    check(s.command_manager().local_command_count() == 0, "nothing is queued");
    s.step();
    check(fl(s.get_unit_waypoints(defender)).empty(), "no destination is made out of nonsense");
}
