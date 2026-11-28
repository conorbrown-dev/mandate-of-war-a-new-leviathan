#include "simulation/control_point_battle.hpp"
#include "data/balance_rules.hpp"
#include "simulation/motion_math.hpp"

#include <algorithm>

namespace rts {

namespace {
using legacy::Single;

// What one unit adds to the capture in one tick, as the old code had it: a fifth of the point a
// second, times the tick's twentieth of a second, each rounded to single precision before they are
// multiplied and the product rounded again.
Single capture_per_unit_per_tick() {
    return Single::from_ratio(1, balance_rules().control_points.capture_seconds_per_unit) *
           Single::from_ratio(1, mow::sim::kTicksPerSecond);
}
// Progress smaller than this on an empty point is what is left over from undoing it: nothing.
Single speck() { return Single::from_ratio(1, 10000); }
}  // namespace

Fixed ControlPointSnapshot::capture_progress() const {
    const Single one = Single::from_int(1);
    const Fixed shown = capture.to_fixed();
    const Fixed short_of_one = Fixed::from_raw(Fixed::kOneRaw - 1);
    if (capture < one && capture > -one) return mow::sim::clamp(shown, -short_of_one, short_of_one);
    return shown;
}

bool ControlPointBattle::begin(const std::vector<ControlPointDefinition>& definitions,
                               FactionId player, FactionId enemy, uint32_t hold_duration_ticks) {
    if (definitions.empty() || definitions.size() > 3 || player == enemy ||
        hold_duration_ticks == 0 || hold_duration_ticks > kMostHoldTicks) {
        return false;
    }

    points_.clear();
    points_.reserve(definitions.size());
    for (const auto& definition : definitions) {
        if (definition.radius <= Fixed::zero()) {
            reset();
            return false;
        }
        points_.push_back(ControlPointSnapshot{definition});
    }
    player_ = player;
    enemy_ = enemy;
    hold_duration_ticks_ = static_cast<int32_t>(hold_duration_ticks);
    hold_elapsed_ticks_ = 0;
    player_has_held_all_points_ = false;
    result_ = ControlPointBattleResult::ACTIVE;
    return true;
}

void ControlPointBattle::reset() {
    points_.clear();
    hold_elapsed_ticks_ = 0;
    hold_duration_ticks_ = 0;
    player_has_held_all_points_ = false;
    result_ = ControlPointBattleResult::INACTIVE;
}

void ControlPointBattle::update(const std::vector<ControlPointUnitPresence>& units) {
    if (result_ != ControlPointBattleResult::ACTIVE) return;

    const Single per_unit = capture_per_unit_per_tick();
    const Single full = Single::from_int(1), none, nothing = speck();
    bool player_holding_all = true;
    bool enemy_holding_all = true;
    for (auto& point : points_) {
        point.friendly_units = 0;
        point.enemy_units = 0;
        for (const auto& unit : units) {
            if (!motion::within(unit.x - point.definition.x, unit.y - point.definition.y, point.definition.radius)) continue;
            if (unit.faction == player_) ++point.friendly_units;
            else if (unit.faction == enemy_) ++point.enemy_units;
        }

        if (point.friendly_units > 0 && point.enemy_units > 0) {
            point.state = ControlPointState::CONTESTED;
        } else if (point.friendly_units > 0) {
            point.capture = std::min(full, point.capture + per_unit * Single::from_int(point.friendly_units));
            point.state = point.capture >= full ? ControlPointState::FRIENDLY : ControlPointState::CONTESTED;
        } else if (point.enemy_units > 0) {
            point.capture = std::max(-full, point.capture - per_unit * Single::from_int(point.enemy_units));
            point.state = point.capture <= -full ? ControlPointState::ENEMY : ControlPointState::CONTESTED;
        } else if (point.capture < nothing && point.capture > -nothing) {
            point.capture = none;
            point.state = ControlPointState::NEUTRAL;
        } else {
            point.state = point.capture > none ? ControlPointState::FRIENDLY : ControlPointState::ENEMY;
        }

        player_holding_all = player_holding_all && point.state == ControlPointState::FRIENDLY &&
            point.friendly_units > 0 && point.enemy_units == 0;
        enemy_holding_all = enemy_holding_all && point.state == ControlPointState::ENEMY &&
            point.enemy_units > 0 && point.friendly_units == 0;
    }

    if (player_holding_all) {
        player_has_held_all_points_ = true;
        ++hold_elapsed_ticks_;
    } else if (enemy_holding_all && player_has_held_all_points_) {
        --hold_elapsed_ticks_;
    } else {
        hold_elapsed_ticks_ = 0;
    }

    if (hold_elapsed_ticks_ >= hold_duration_ticks_) result_ = ControlPointBattleResult::VICTORY;
    if (hold_elapsed_ticks_ <= -hold_duration_ticks_) result_ = ControlPointBattleResult::DEFEAT;
}

} // namespace rts
