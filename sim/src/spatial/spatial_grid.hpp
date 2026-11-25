#pragma once

#include <cstdint>
#include <cmath>
#include <unordered_map>
#include <vector>
#include <algorithm>

#include "ecs/entity.hpp"
#include "ecs/components/weapon.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

struct Position {
    float x, y, z;
};

struct Velocity {
    float x, y, z;
};

struct Health {
    Health() : current(0.0f), max(1.0f), is_dead(false) {}
    Health(float c, float m) : current(c), max(m), is_dead(c <= 0.0f) {}
    Health(float c, float m, bool d) : current(c), max(m), is_dead(d) {}
    
    float current;
    float max;
    bool is_dead;
};

struct UnitData {
    float speed;
    float view_range;
    int unit_type = -1;
    float intel_range = 0.0f; // Unidentified contacts only; never grants sight.
    // Cruise altitude in metres while flying; zero for ground units and ships.
    float flight_altitude = 0.0f;
};

// Lightweight deterministic ground-motion state; no rigid bodies required.
struct GroundSteering {
    float heading = 0.0f;
    float desired_heading = 0.0f;
    float current_speed = 0.0f;
    float acceleration = 5.0f;
    float deceleration = 8.0f;
    float turn_rate = 1.8f;
    float turn_rate_at_speed = 1.0f;
    float minimum_turn_radius = 8.0f;
    float max_reverse_speed = 0.0f;
    float reverse_preference_threshold = 2.2f;
    float steering_response = 1.0f;
    // Maximum low-speed yaw authority in radians/second. This permits bounded
    // maneuvering below the speed where a driving-radius-only limit is useful.
    float maneuver_turn_rate = 0.0f;
    bool can_pivot_turn = false;
    // Half the hull length; separation keeps centres this far plus the
    // neighbour's radius apart.
    float footprint_radius = 4.0f;
    // Where the unit last finished a move. A moving unit whose destination is
    // the same spot may stop when it touches this unit (crowded arrival).
    bool has_settled_goal = false;
    float settled_goal_x = 0.0f;
    float settled_goal_y = 0.0f;
    // A stopped unit that was overlapped drives a short way to a free spot (a
    // real move order, so it turns and accelerates like any other drive). It
    // is yielding until it arrives, is given another order, or times out; for
    // a few ticks afterwards it is not asked to yield again.
    bool yielding = false;
    uint16_t yield_ticks_left = 0;
    uint16_t yield_cooldown = 0;
    // After a search for a free spot found none (a packed crowd), the unit is
    // forced apart from its neighbours for a few ticks before searching again.
    uint8_t yield_retry = 0;
    // Where the unit stood when it first stepped aside. Once the way is clear
    // it drives back, so a formation that a passing unit shouldered through
    // closes up again. Given up after kYieldReturnWaitTicks if never clear.
    bool yield_home_valid = false;
    float yield_home_x = 0.0f;
    float yield_home_y = 0.0f;
    uint16_t yield_home_wait = 0;
};

class SpatialGrid {
public:
    // Every field that can change what happens next, in a fixed order, for the
    // full-state hash and save files. See src/simulation/manager_state.cpp.
    void write(mow::sim::ByteWriter& out) const;
    // The mirror of write(): replaces this state from bytes. False (state unspecified, the
    // caller discards it) when the buffer is short or names something that cannot exist.
    bool read(mow::sim::ByteReader& in);

    SpatialGrid(float cell_size = 100.0f)
        : cell_size_(cell_size) {}
    
    void clear() {
        grid_.clear();
        positions_.clear();
        entity_to_cell_.clear();
    }
    
    void insert(EntityId entity, float x, float y) {
        remove(entity);
        auto key = cell_key(x, y);
        grid_[key].push_back(entity);
        entity_to_cell_[entity] = key;
        positions_[entity] = {x, y, 0.0f};
    }

    void remove(EntityId entity) {
        auto cell_key_it = entity_to_cell_.find(entity);
        if (cell_key_it != entity_to_cell_.end()) {
            auto cell = grid_.find(cell_key_it->second);
            if (cell != grid_.end()) {
                auto& entities = cell->second;
                entities.erase(std::remove(entities.begin(), entities.end(), entity), entities.end());
                if (entities.empty()) {
                    grid_.erase(cell);
                }
            }
            entity_to_cell_.erase(cell_key_it);
        }
        positions_.erase(entity);
    }
    
    void update(EntityId entity, float x, float y) {
        auto key = cell_key(x, y);
        
        auto it = entity_to_cell_.find(entity);
        if (it != entity_to_cell_.end() && it->second == key) {
            positions_[entity] = {x, y, 0.0f};
            return;
        }
        
        if (it != entity_to_cell_.end()) {
            auto old_cell = grid_.find(it->second);
            if (old_cell != grid_.end()) {
                auto& entities = old_cell->second;
                entities.erase(std::remove(entities.begin(), entities.end(), entity), entities.end());
                if (entities.empty()) {
                    grid_.erase(old_cell);
                }
            }
        }
        
        auto& cell = grid_[key];
        cell.push_back(entity);
        entity_to_cell_[entity] = key;
        positions_[entity] = {x, y, 0.0f};
    }
    
    std::vector<EntityId> query_in_region(float x, float y, float radius) const {
        std::vector<EntityId> result;
        float r2 = radius * radius;
        
        auto min_cell = cell_key(x - radius, y - radius);
        auto max_cell = cell_key(x + radius, y + radius);
        
        for (int cx = min_cell.first; cx <= max_cell.first; ++cx) {
            for (int cy = min_cell.second; cy <= max_cell.second; ++cy) {
                auto it = grid_.find({cx, cy});
                if (it != grid_.end()) {
                    for (auto entity : it->second) {
                        auto pos = positions_.find(entity);
                        if (pos != positions_.end()) {
                            float dx = pos->second.x - x;
                            float dy = pos->second.y - y;
                            if (dx * dx + dy * dy <= r2) {
                                result.push_back(entity);
                            }
                        }
                    }
                }
            }
        }
        // Cells keep entities in the order they arrived, which is history. Results
        // are ascending ids so they depend only on where things are.
        std::sort(result.begin(), result.end());
        return result;
    }
    
    std::vector<EntityId> query_all() const {
        std::vector<EntityId> result;
        result.reserve(positions_.size());
        for (const auto& cell : grid_) {
            for (auto entity : cell.second) {
                if (positions_.find(entity) != positions_.end()) {
                    result.push_back(entity);
                }
            }
        }
        // The cells live in an unordered map, so the walk above visits them in
        // the standard library's order, which differs between machines. Callers
        // (fire order among them) get ascending ids instead.
        std::sort(result.begin(), result.end());
        return result;
    }

    size_t position_count() const { return positions_.size(); }

private:
    using CellKey = std::pair<int, int>;
    
    struct CellKeyHash {
        size_t operator()(const CellKey& k) const {
            return std::hash<int>()(k.first) * 31 + std::hash<int>()(k.second);
        }
    };
    
    CellKey cell_key(float x, float y) const {
        return {
            static_cast<int>(std::floor(x / cell_size_)),
            static_cast<int>(std::floor(y / cell_size_))
        };
    }
    
    float cell_size_;
    std::unordered_map<CellKey, std::vector<EntityId>, CellKeyHash> grid_;
    std::unordered_map<EntityId, Position> positions_;
    std::unordered_map<EntityId, CellKey> entity_to_cell_;
};

} // namespace rts
