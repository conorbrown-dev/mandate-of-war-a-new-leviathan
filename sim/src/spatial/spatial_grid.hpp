#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

#include "data/balance_rules.hpp"
#include "mow/sim/trig.hpp"
#include "ecs/entity.hpp"
#include "simulation/number_types.hpp"
#include "simulation/motion_math.hpp"
#include "ecs/components/weapon.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

// Where a thing is, in metres, and how far it goes in a second.
struct Position {
    Fixed x, y, z;
};

struct Velocity {
    Fixed x, y, z;
};

struct Health {
    Health() : max(Amount::one()), is_dead(false) {}
    Health(Amount c, Amount m) : current(c), max(m), is_dead(c <= Amount::zero()) {}
    Health(Amount c, Amount m, bool d) : current(c), max(m), is_dead(d) {}

    Amount current;
    Amount max;
    bool is_dead;
};

struct UnitData {
    Fixed speed;        // metres a second
    Fixed view_range;   // metres
    int unit_type = -1;
    Fixed intel_range{};  // Unidentified contacts only; never grants sight.
    // Cruise altitude in metres while flying; zero for ground units and ships.
    Fixed flight_altitude{};
};

// Lightweight deterministic ground-motion state; no rigid bodies required.
// Headings run from +y toward +x. Lengths are metres, speeds metres a second, turn rates
// radians a second.
struct GroundSteering {
    mow::sim::Angle heading;
    mow::sim::Angle desired_heading;
    Fixed current_speed;
    // Until a unit's own figures are given, the chassis holds the balance figures' unit defaults.
    Fixed acceleration = balance_rules().unit_defaults.steering_acceleration;
    Fixed deceleration = balance_rules().unit_defaults.steering_deceleration;
    Fixed turn_rate = balance_rules().unit_defaults.steering_turn_rate;
    Fixed turn_rate_at_speed = balance_rules().unit_defaults.steering_turn_rate_at_speed;
    Fixed minimum_turn_radius = balance_rules().unit_defaults.steering_minimum_turn_radius;
    Fixed max_reverse_speed = balance_rules().unit_defaults.steering_max_reverse_speed;
    // A goal this far round or further from the way the unit faces is reversed to: the angle in
    // radians, for the steering, and the same figure as a binary angle, for the cosine a unit
    // making room tests its spots against. Both come straight from the unit data's number.
    Fixed reverse_preference_threshold = balance_rules().unit_defaults.steering_reverse_preference_threshold;
    mow::sim::Angle reverse_preference_angle = balance_rules().unit_defaults.steering_reverse_preference_angle;
    Fixed steering_response = balance_rules().unit_defaults.steering_response;
    // Maximum low-speed yaw authority in radians/second. This permits bounded
    // maneuvering below the speed where a driving-radius-only limit is useful.
    Fixed maneuver_turn_rate = balance_rules().unit_defaults.steering_maneuver_turn_rate;
    bool can_pivot_turn = balance_rules().unit_defaults.steering_can_pivot_turn;
    // Half the hull length; separation keeps centres this far plus the
    // neighbour's radius apart.
    Fixed footprint_radius = balance_rules().unit_defaults.footprint_radius;
    // Where the unit last finished a move. A moving unit whose destination is
    // the same spot may stop when it touches this unit (crowded arrival).
    bool has_settled_goal = false;
    Fixed settled_goal_x;
    Fixed settled_goal_y;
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
    // closes up again. Given up after yield_return_wait_ticks if never clear.
    bool yield_home_valid = false;
    Fixed yield_home_x;
    Fixed yield_home_y;
    uint16_t yield_home_wait = 0;
};

// Where every unit is, bucketed in square cells so "who is near here" never compares every unit with
// every other. A cell is found by exact integer floor division, so the cell a unit is in never
// depends on a rounding.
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

    SpatialGrid(Fixed cell_size = Fixed::from_int(100))
        : cell_size_(cell_size) {}

    void clear() {
        grid_.clear();
        slots_.clear();
        count_ = 0;
    }

    void insert(EntityId entity, Fixed x, Fixed y) {
        remove(entity);
        place(entity, x, y);
    }

    void remove(EntityId entity) {
        Slot* slot = slot_of(entity);
        if (!slot) return;
        leave_cell(entity, slot->cell);
        slot->present = false;
        --count_;
    }

    void update(EntityId entity, Fixed fx, Fixed fy) {
        Slot* slot = slot_of(entity);
        if (slot && slot->cell == cell_key(fx, fy)) {
            slot->x = fx;
            slot->y = fy;
            return;
        }
        if (slot) remove(entity);
        place(entity, fx, fy);
    }

    // Everyone within `reach` of (cx, cy), edge included, ascending by id. Compared exactly.
    std::vector<EntityId> query_in_region(Fixed cx, Fixed cy, Fixed reach) const {
        std::vector<EntityId> result;
        const CellKey low = cell_key(cx - reach, cy - reach);
        const CellKey high = cell_key(cx + reach, cy + reach);
        for (int64_t column = low.first; column <= high.first; ++column) {
            for (int64_t row = low.second; row <= high.second; ++row) {
                const auto cell = grid_.find({column, row});
                if (cell == grid_.end()) continue;
                for (const EntityId entity : cell->second) {
                    const Slot& slot = slots_[entity];
                    if (motion::within(slot.x - cx, slot.y - cy, reach)) result.push_back(entity);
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
