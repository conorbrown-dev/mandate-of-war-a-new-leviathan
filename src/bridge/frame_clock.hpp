#pragma once

// The frame clock: turns real elapsed time into whole simulation ticks.
//
// This is the bridge's job, not the simulation's. The simulation only knows ticks: it runs one
// when asked (Simulation::step) and has no idea how long a tick took. A renderer calls advance()
// once a frame with the real seconds that passed; the clock adds them (scaled by the game speed)
// to an accumulator and steps the simulation once per 50 ms it holds. What is left over is the
// fraction of the next tick, which the view uses to blend between the last two snapshots.
//
// Nothing here changes what a tick does. Speed, the cap and the accumulator are session pacing:
// they are not saved, not hashed and not in a replay (a replay is ticks and commands).
//
// Godot-free on purpose, so the pacing rules are tested without the engine (tests/test_frame_clock.cpp).

#include <cstdint>

#include "simulation/simulation.hpp"

namespace rts::bridge {

// Where a tick may have to wait for someone else, as in a network match. While one is set the
// clock asks it for each tick instead of stepping the simulation, and the speed is 1: peers
// tick together.
class TickGate {
public:
    virtual ~TickGate() = default;
    // Runs exactly one tick, or none: false when it cannot run now.
    virtual bool run_tick() = 0;
};

class FrameClock {
public:
    static constexpr double kTickMs = 50.0;
    // A frame longer than this is treated as this long: after a stall (a drag, a breakpoint, a
    // slow load) the game does not try to catch up on all of it. The unused time is dropped.
    static constexpr double kMaxFrameSeconds = 0.25;
    // The most ticks one advance() will run. At the fastest speed (1.75) a longest frame is 437.5 ms,
    // 8.75 ticks, so 9 keeps every fraction of every valid frame; anything beyond is dropped, not queued.
    static constexpr int kDefaultMaxTicksPerFrame = 9;
    static constexpr double kMinSpeed = 0.25;
    static constexpr double kMaxSpeed = 1.75;
    // While a gate holds a tick back, no more than this many ticks stay owed, so that the
    // wait is not followed by a burst. The rest of the time is dropped.
    static constexpr int kMaxOwedTicksWhileWaiting = 2;

    explicit FrameClock(Simulation& simulation, int max_ticks_per_frame = kDefaultMaxTicksPerFrame);

    // Runs the ticks that `real_seconds` of wall time bought and returns how many. Does nothing
    // (returns 0) before the simulation starts, after it stops, or for a time that is not a
    // positive finite number.
    int advance(double real_seconds);

    // How far into the next tick the clock is, 0 up to (not including) 1.
    double fraction() const;

    // Sets or (with null) clears the gate. Setting one drops the speed back to 1 for good:
    // leaving a network match does not bring an old fast speed back. The gate must outlive
    // its time here.
    void set_gate(TickGate* gate);
    bool speed_locked() const { return gate_ != nullptr; }

    // The pacing multiplier. set_speed returns false, and changes nothing, for a value outside
    // 0.25..1.75 (or NaN), and for every value while a gate is set.
    bool set_speed(double scale);
    double speed() const;

    // A new match: normal speed, no half-run tick.
    void reset();

    // Wall time the last tick took, in milliseconds. A diagnostic for the profiler and the HUD.
    double last_tick_ms() const { return last_tick_ms_; }
    // Ticks dropped because a frame wanted more than the cap, and seconds of stall discarded,
    // since the last reset. A debugging aid: both are zero in a healthy game.
    uint64_t dropped_ticks() const { return dropped_ticks_; }

private:
    Simulation& simulation_;
    TickGate* gate_ = nullptr;
    int max_ticks_;
    double speed_ = 1.0;
    double accumulator_ms_ = 0.0;
    double last_tick_ms_ = 0.0;
    uint64_t dropped_ticks_ = 0;
};

}  // namespace rts::bridge
