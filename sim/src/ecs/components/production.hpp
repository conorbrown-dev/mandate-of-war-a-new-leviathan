#pragma once

#include <cstdint>
#include <vector>
#include <queue>
#include <string>

#include "ecs/entity.hpp"
#include "factions.hpp"
#include "resources.hpp"

namespace rts {

struct ResourceNode {
    float x, y;
    Amount amount;
    Amount max_amount;
    enum class Type : uint8_t {
        METAL,
        ENERGY
    } type;
    bool depleted;
};

struct Extractor {
    float x, y;
    EntityId resource_node_id;
    Amount extraction_rate;   // per tick
    float last_extraction_tick;
    bool active;
    EntityId storage_id = INVALID_ENTITY;
};

struct Storage {
    float x, y;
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
    float build_progress;
    Amount total_cost_metal;
    Amount total_cost_energy;
    float build_time_seconds;
    bool completed;
    uint8_t structure_type = 0;
    std::string display_name;
    float target_x = 0.0f;
    float target_y = 0.0f;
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
    float build_speed_metal;
    float build_speed_energy;
    int active_jobs;
    int max_jobs;
};

struct Transport {
    float x, y;
    float target_x, target_y;
    float metal_cargo;
    float energy_cargo;
    float cargo_capacity;
    float speed;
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
