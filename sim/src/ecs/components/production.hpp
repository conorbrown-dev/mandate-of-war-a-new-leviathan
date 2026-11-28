#pragma once

#include <cstdint>
#include <vector>
#include <queue>
#include <string>

#include "simulation/number_types.hpp"
#include "ecs/entity.hpp"
#include "factions.hpp"
#include "resources.hpp"

namespace rts {

struct ResourceNode {
    Fixed x, y;
    Amount amount;
    Amount max_amount;
    enum class Type : uint8_t {
        METAL,
        ENERGY
    } type;
    bool depleted;
};

struct Extractor {
    Fixed x, y;
    EntityId resource_node_id;
    Amount extraction_rate;   // per tick
    uint32_t last_extraction_tick;
    bool active;
    EntityId storage_id = INVALID_ENTITY;
};

struct Storage {
    Fixed x, y;
    Amount metal_storage;
    Amount energy_storage;
    Amount metal_capacity;
    Amount energy_capacity;
    // Phase-1 canonical state. Legacy fields above remain only as a narrow
    // compatibility bridge for old production/content consumers; Phase 2
    // moves those consumers to this state and deletes the bridge.
    TacticalResources tactical{};
};

struct ConstructionQueueEntry {
    EntityId entity_id;
    enum class Type : uint8_t {
        BUILDING,
        UNIT
    } type;
    UnitType unit_type;  // Valid when type == UNIT
    FactionId faction_id; // Faction producing the unit
    // Progress is whole ticks of work, done_ticks of total_ticks. A job of no ticks never advances.
    uint32_t done_ticks = 0;
    Amount total_cost_metal;
    Amount total_cost_energy;
    uint32_t total_ticks = 0;
    bool completed;
    uint8_t structure_type = 0;
    std::string display_name;
    Fixed target_x;
    Fixed target_y;
    uint8_t graded_structure = 0; // Valid for an earthworks job
    Amount total_cost_fuel;
    // A job paid for as it is built (a structure, earthworks) takes its price from the store a share
    // at a time, and these are what it has taken. A unit's price is reserved whole when queued.
    bool pays_as_built = false;
    Amount paid_metal;
    Amount paid_fuel;
};

struct ProductionLine {
    EntityId storage_id;
    std::queue<ConstructionQueueEntry> queue;
    Amount build_speed_metal;
    Amount build_speed_energy;
    int active_jobs;
    int max_jobs;
};

struct Transport {
    Fixed x, y;
    Fixed target_x, target_y;
    Amount metal_cargo;
    Amount energy_cargo;
    Amount cargo_capacity;
    Fixed speed;
    enum class State : uint8_t {
        IDLE,
        TO_STORAGE,
        TO_CONSTRUCTION,
        WAITING
    } state;
    EntityId source_storage_id;
    EntityId destination_id;
};

} // namespace rts
