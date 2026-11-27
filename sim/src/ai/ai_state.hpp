#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <vector>

#include "simulation/coord.hpp"
#include "ai/ai_doctrine.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/entity.hpp"
#include "mow/sim/bytes.hpp"

namespace rts {

// A patch of the search area and when it was last watched or sent to.
struct AiSector {
    Coord x = 0.0f, y = 0.0f;
    uint32_t last_seen_tick = 0;
    uint32_t last_tasked_tick = 0;
};

struct AiScoutTask {
    size_t sector = 0;
    uint32_t tasked_tick = 0;
};

// Everything one AI player remembers between decisions, as plain data.
//
// A world resource: AIManager is the system that decides, and keeps nothing
// of its own except a pointer to the simulation it reads. Sets and maps are
// ordered by entity id, so iterating them gives the same order on every
// machine. The AI knows only what a player could know; this is its memory.
struct AiState {
    FactionId faction_id = FactionId::MASS_WARFARE;

    // What it currently sees.
    std::vector<EntityId> visible_units;
    std::vector<EntityId> enemy_units;
    std::vector<std::vector<EntityId>> army_groups;
    EntityId focus_target = INVALID_ENTITY;
    EntityId expansion_target = INVALID_ENTITY;
    Coord front_x = 0.0f, front_y = 0.0f;
    Coord staging_x = 0.0f, staging_y = 0.0f;

    // Search for the enemy.
    bool assault_active = false;
    Coord area_min_x = 0.0f, area_min_y = 0.0f, area_max_x = 0.0f, area_max_y = 0.0f;
    std::vector<AiSector> sectors;
    std::map<EntityId, AiScoutTask> scout_tasks;
    // Each small group of a wave searches its own sector.
    std::map<EntityId, AiScoutTask> sweep_tasks;
    Coord sweep_x = 0.0f, sweep_y = 0.0f;
    uint32_t next_sweep_tick = 0;
    // Scouts ordered but not yet on the map, so a slow queue does not over-order.
    int scouts_on_order = 0;
    std::set<EntityId> arrived_scouts;

    // Ordering counters and timers (all in ticks).
    uint32_t next_flight_tick = 0;
    int recon_flights_ordered = 0;
    int airfield_orders = 0;
    int fuel_shipments_ordered = 0;
    uint32_t next_fuel_order_tick = 0;
    uint32_t next_airfield_tick = 0;
    uint32_t next_paradrop_tick = 0;
    int paradrops_ordered = 0;

    // Sites the AI cannot know about yet, and sites it has seen in enemy hands.
    bool sites_surveyed = false;
    std::set<EntityId> unknown_sites;
    std::set<EntityId> enemy_sites;

    // Waves.
    int next_wave_size = 0;
    int wave_growth = 0;
    int max_wave = 0;
    // The briefing's wave numbers, used when the style leaves them to the scenario.
    int scenario_first_wave = 0;
    int scenario_wave_growth = 0;
    int scenario_max_wave = 0;
    int waves_launched = 0;

    // Style and difficulty. Both stay in force across reset() until changed.
    AIDoctrine doctrine;
    AIDifficulty difficulty;

    std::set<EntityId> home_guard;
    // The units sent to take a port, and the port they are bound for (0 if none).
    std::set<EntityId> port_squad;
    uint32_t port_target = 0;
    uint32_t port_repair_target = 0;
    uint32_t next_repair_order_tick = 0;
    int port_repair_orders = 0;
    int sea_orders = 0;

    // When each enemy now in sight was first seen, for the reaction delay.
    std::map<EntityId, uint32_t> first_seen;
    size_t order_cursor = 0;
    size_t mixed_cursor = 0;
    EntityId expansion_unit = INVALID_ENTITY;
    std::set<EntityId> committed;

    uint32_t ticks_since_decision = 0;
    uint32_t decision_interval_ticks = 20;   // never 0
    bool objective_set = false;
    Coord objective_x = 0.0f, objective_y = 0.0f;
};

void write_ai_state(mow::sim::ByteWriter& out, const AiState& state);
// Replaces `state`. False on a short or malformed buffer.
bool read_ai_state(mow::sim::ByteReader& in, AiState& state);

} // namespace rts
