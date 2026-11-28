#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

#include "ecs/entity.hpp"
#include "simulation/coord.hpp"
#include "ecs/components/weapon.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

struct Position {
    Coord x, y, z;
};

struct Velocity {
    Coord x, y, z;
};

struct Health {
    Health() : max(Amount::one()), is_dead(false) {}
    Health(Amount c, Amount m) : current(c), max(m), is_dead(c <= Amount::zero()) {}
    Health(Amount c, Amount m, bool d) : current(c), max(m), is_dead(d) {}
    // Unit data and test fixtures still give these as numbers.
    Health(Coord c, Coord m) : Health(to_amount(c), to_amount(m)) {}
    Health(Coord c, Coord m, bool d) : Health(to_amount(c), to_amount(m), d) {}

    Amount current;
    Amount max;
    bool is_dead;
};

struct UnitData {
    Fixed speed;        // metres a second
    Fixed view_range;   // metres
    int unit_type = -1;
    Fixed intel_range;  // Unidentified contacts only; never grants sight.
    // Cruise altitude in metres while flying; zero for ground units and ships.
    Fixed flight_altitude;
};

// Lightweight deterministic ground-motion state; no rigid bodies required.
struct GroundSteering {
    Coord heading = 0.0f;
    Coord desired_heading = 0.0f;
    Coord current_speed = 0.0f;
    Coord acceleration = 5.0f;
    Coord deceleration = 8.0f;
    Coord turn_rate = 1.8f;
    Coord turn_rate_at_speed = 1.0f;
    Coord minimum_turn_radius = 8.0f;
    Coord max_reverse_speed = 0.0f;
    Coord reverse_preference_threshold = 2.2f;
    Coord steering_response = 1.0f;
    // Maximum low-speed yaw authority in radians/second. This permits bounded
    // maneuvering below the speed where a driving-radius-only limit is useful.
    Coord maneuver_turn_rate = 0.0f;
    bool can_pivot_turn = false;
    // Half the hull length; separation keeps centres this far plus the
    // neighbour's radius apart.
    Coord footprint_radius = 4.0f;
    // Where the unit last finished a move. A moving unit whose destination is
    // the same spot may stop when it touches this unit (crowded arrival).
    bool has_settled_goal = false;
    Coord settled_goal_x = 0.0f;
    Coord settled_goal_y = 0.0f;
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
    Coord yield_home_x = 0.0f;
    Coord yield_home_y = 0.0f;
    uint16_t yield_home_wait = 0;
};

// Where every unit is, bucketed in square cells so "who is near here" never compares every unit with
// every other. Since S15 a position is Fixed and a cell is found by exact integer floor division, so
// the cell a unit is in never depends on a rounding; the callers still speak Coord at the edge.
// Cells are an ordered map and units are looked up by id in a vector: nothing here iterates in an
// order the standard library chooses. Every query returns ascending ids.
class SpatialGrid {
public:
    // Every field that can change what happens next, in a fixed order, for the
    // full-state hash and save files. See src/simulation/manager_state.cpp.
    void write(mow::sim::ByteWriter& out) const;
    // The mirror of write(): replaces this state from bytes. False (state unspecified, the
    // caller discards it) when the buffer is short or names something that cannot exist.
    bool read(mow::sim::ByteReader& in);

    SpatialGrid(Coord cell_size = 100)
        : cell_size_(to_fixed(cell_size)) {}

    void clear() {
        grid_.clear();
        slots_.clear();
        count_ = 0;
    }

    void insert(EntityId entity, Coord x, Coord y) {
        remove(entity);
        place(entity, to_fixed(x), to_fixed(y));
    }

    void remove(EntityId entity) {
        Slot* slot = slot_of(entity);
        if (!slot) return;
        leave_cell(entity, slot->cell);
        slot->present = false;
        --count_;
    }

    void update(EntityId entity, Coord x, Coord y) {
        const Fixed fx = to_fixed(x), fy = to_fixed(y);
        Slot* slot = slot_of(entity);
        if (slot && slot->cell == cell_key(fx, fy)) {
            slot->x = fx;
            slot->y = fy;
            return;
        }
        if (slot) remove(entity);
        place(entity, fx, fy);
    }

    // Everyone within `radius` of (x, y), ascending by id. Distances are compared squared, in Fixed.
    std::vector<EntityId> query_in_region(Coord x, Coord y, Coord radius) const {
        std::vector<EntityId> result;
        const Fixed cx = to_fixed(x), cy = to_fixed(y), reach = to_fixed(radius);
        const Fixed r2 = reach * reach;
        const CellKey low = cell_key(cx - reach, cy - reach);
        const CellKey high = cell_key(cx + reach, cy + reach);
        for (int64_t column = low.first; column <= high.first; ++column) {
            for (int64_t row = low.second; row <= high.second; ++row) {
                const auto cell = grid_.find({column, row});
                if (cell == grid_.end()) continue;
                for (const EntityId entity : cell->second) {
                    const Slot& slot = slots_[entity];
                    if (mow::sim::length_squared(slot.x - cx, slot.y - cy) <= r2) result.push_back(entity);
                }
            }
        }
        // Cells keep entities in the order they arrived, which is history. Results
        // are ascending ids so they depend only on where things are.
        std::sort(result.begin(), result.end());   // total-order: ids are unique
        return result;
    }

    // Every unit in the grid, ascending by id.
    std::vector<EntityId> query_all() const {
        std::vector<EntityId> result;
        result.reserve(count_);
        for (size_t id = 0; id < slots_.size(); ++id) {
            if (slots_[id].present) result.push_back(static_cast<EntityId>(id));
        }
        return result;
    }

    size_t position_count() const { return count_; }

private:
    using CellKey = std::pair<int64_t, int64_t>;

    struct Slot {
        bool present = false;
        Fixed x, y;
        CellKey cell{0, 0};
    };

    // floor(a / b) for b > 0, exact in integers.
    static int64_t floor_div(int64_t a, int64_t b) {
        int64_t quotient = a / b;
        if ((a % b != 0) && (a < 0)) --quotient;
        return quotient;
    }

    CellKey cell_key(Fixed x, Fixed y) const {
        return {floor_div(x.raw(), cell_size_.raw()), floor_div(y.raw(), cell_size_.raw())};
    }

    Slot* slot_of(EntityId entity) {
        return entity < slots_.size() && slots_[entity].present ? &slots_[entity] : nullptr;
    }

    void place(EntityId entity, Fixed x, Fixed y) {
        if (entity >= slots_.size()) slots_.resize(static_cast<size_t>(entity) + 1);
        Slot& slot = slots_[entity];
        slot.present = true;
        slot.x = x;
        slot.y = y;
        slot.cell = cell_key(x, y);
        grid_[slot.cell].push_back(entity);
        ++count_;
    }

    void leave_cell(EntityId entity, const CellKey& key) {
        const auto cell = grid_.find(key);
        if (cell == grid_.end()) return;
        auto& entities = cell->second;
        entities.erase(std::remove(entities.begin(), entities.end(), entity), entities.end());
        if (entities.empty()) grid_.erase(cell);
    }

    Fixed cell_size_;
    std::map<CellKey, std::vector<EntityId>> grid_;
    std::vector<Slot> slots_;     // indexed by entity id
    size_t count_ = 0;
};

} // namespace rts
