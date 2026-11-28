#pragma once

#include <concepts>
#include <cstdint>
#include <vector>

#include "simulation/number_types.hpp"
#include "simulation/legacy_single.hpp"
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
    Fixed x;
    Fixed y;
    Fixed radius = Fixed::from_int(20);
};

struct ControlPointUnitPresence {
    FactionId faction = FactionId::ELITE_PRECISION;
    Fixed x;
    Fixed y;
};

struct ControlPointSnapshot {
    ControlPointDefinition definition;
    ControlPointState state = ControlPointState::NEUTRAL;
    // -1 is fully enemy control, +1 is fully player control. It is summed in the old single
    // precision, because the ticks on which a point changes hands depend on how that sum rounds,
    // whatever mix of units and sides has been at work: one unit takes 101 ticks, not 100.
    legacy::Single capture;
    uint32_t friendly_units = 0;
    uint32_t enemy_units = 0;

    // For presentation, which shows native capture feedback: the capture to the nearest 1/65536,
    // held short of +1 and -1 until it gets there.
    Fixed capture_progress() const;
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

    // A unit alone takes a neutral point in about this long; more take it that many times faster.
    static constexpr int kCaptureSecondsPerUnit = 5;
    static constexpr uint32_t kMostHoldTicks = 1000000000u;

    // `hold_duration_ticks` is how long all the points must be held to win: 1 to kMostHoldTicks.
    bool begin(const std::vector<ControlPointDefinition>& points, FactionId player,
               FactionId enemy, uint32_t hold_duration_ticks);
    // A time in milliseconds, as this once took, must not be cut to a count of ticks.
    template <std::floating_point Time>
    bool begin(const std::vector<ControlPointDefinition>&, FactionId, FactionId, Time) = delete;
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
