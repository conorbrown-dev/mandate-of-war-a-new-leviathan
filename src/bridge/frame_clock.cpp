#include "bridge/frame_clock.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace rts::bridge {

FrameClock::FrameClock(Simulation& simulation, int max_ticks_per_frame)
    : simulation_(simulation), max_ticks_(std::max(1, max_ticks_per_frame)) {}

double FrameClock::fraction() const {
    // A tick that is owed and held back would read as a whole tick: show the newest state.
    return std::min(accumulator_ms_ / kTickMs, 0.999999);
}

void FrameClock::set_gate(TickGate* gate) {
    gate_ = gate;
    if (gate_) speed_ = 1.0;
}

bool FrameClock::set_speed(double scale) {
    if (gate_) return false;
    if (!std::isfinite(scale) || scale < kMinSpeed || scale > kMaxSpeed) return false;
    speed_ = scale;
    return true;
}

double FrameClock::speed() const { return speed_; }

void FrameClock::reset() {
    speed_ = 1.0;
    accumulator_ms_ = 0.0;
    last_tick_ms_ = 0.0;
    dropped_ticks_ = 0;
}

int FrameClock::advance(double real_seconds) {
    if (!simulation_.is_running() || !std::isfinite(real_seconds) || real_seconds <= 0.0) return 0;
    // Clamp the incoming wall time first, then scale it, so a stalled frame is bounded and the
    // leftover fraction of a tick is kept exactly (capping the scaled sum would lose time at
    // the slowest and fastest speeds).
    accumulator_ms_ += std::min(real_seconds, kMaxFrameSeconds) * 1000.0 * speed();

    int ticks = 0;
    while (accumulator_ms_ >= kTickMs && ticks < max_ticks_) {
        const auto started = std::chrono::steady_clock::now();
        if (!gate_) {
            simulation_.step();
        } else if (!gate_->run_tick()) {
            accumulator_ms_ = std::min(accumulator_ms_, kMaxOwedTicksWhileWaiting * kTickMs);
            return ticks;
        }
        last_tick_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        accumulator_ms_ -= kTickMs;
        ++ticks;
        if (!simulation_.is_running()) break;
    }
    if (accumulator_ms_ >= kTickMs) {
        // The cap was hit: keep only the fraction of a tick, drop the whole ticks we did not run.
        const double whole = std::floor(accumulator_ms_ / kTickMs);
        dropped_ticks_ += static_cast<uint64_t>(whole);
        accumulator_ms_ -= whole * kTickMs;
    }
    return ticks;
}

}  // namespace rts::bridge
