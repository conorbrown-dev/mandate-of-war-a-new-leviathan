#pragma once

#include <cstdint>
#include <vector>

#include "simulation/coord.hpp"
#include "ecs/components/factions.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

enum class ControlPointState : uint8_t {
    NEUTRAL = 0,
    FRIENDLY = 1,
    ENEMY = 2,
    CONTESTED = 3,
};

enum class ControlPointBattleResult : uint8_t {
    INACTIVE = 0,
    ACTIVE = 1,
    VICTORY = 2,
    DEFEAT = 3,
};

struct ControlPointDefinition {
    Coord x = 0.0f;
    Coord y = 0.0f;
    Coord radius = 20.0f;
};

struct ControlPointUnitPresence {
    FactionId faction = FactionId::ELITE_PRECISION;
    Coord x = 0.0f;
    Coord y = 0.0f;
};

struct ControlPointSnapshot {
    ControlPointDefinition definition;
    ControlPointState state = ControlPointState::NEUTRAL;
    // -1 is fully enemy control, +1 is fully player control. The value is
    // intentionally exposed so presentation can show native capture feedback.
    Coord capture_progress = 0.0f;
    uint32_t friendly_units = 0;
    uint32_t enemy_units = 0;
};

// Deterministic, match-local objective rules. This deliberately does not
// mutate the broader territorial-control manager: a tactical point is an
// explicit skirmish objective rather than a replacement territory system.
class ControlPointBattle {
public:
    // Every field that can change what happens next, in a fixed order, for the
    // full-state hash and save files. See src/simulation/manager_state.cpp.
    void write(mow::sim::ByteWriter& out) const;
    // The mirror of write(): replaces this state from bytes. False (state unspecified, the
    // caller discards it) when the buffer is short or names something that cannot exist.
    bool read(mow::sim::ByteReader& in);

    static constexpr Coord kCaptureRatePerUnitPerSecond = 0.20f;

    bool begin(const std::vector<ControlPointDefinition>& points, FactionId player,
               FactionId enemy, Coord hold_duration_ms);
    void reset();
    void update(const std::vector<ControlPointUnitPresence>& units);   // one tick

    bool active() const { return result_ == ControlPointBattleResult::ACTIVE; }
    ControlPointBattleResult result() const { return result_; }
    // How long all points have been held (negative while the enemy takes it back), and how long wins.
    int32_t hold_elapsed_ticks() const { return hold_elapsed_ticks_; }
    int32_t hold_duration_ticks() const { return hold_duration_ticks_; }
    const std::vector<ControlPointSnapshot>& points() const { return points_; }

private:
    FactionId player_ = FactionId::ELITE_PRECISION;
    FactionId enemy_ = FactionId::MASS_WARFARE;
    ControlPointBattleResult result_ = ControlPointBattleResult::INACTIVE;
    int32_t hold_elapsed_ticks_ = 0;
    int32_t hold_duration_ticks_ = 0;
    bool player_has_held_all_points_ = false;
    std::vector<ControlPointSnapshot> points_;
};

} // namespace rts
