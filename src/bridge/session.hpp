#pragma once

// The bridge's whole job, as one small class with no engine in it.
//
//   submit_command   the one way an order gets in. It becomes a command that the next tick applies.
//   advance          real seconds in, whole ticks out (the frame clock), then one snapshot of the
//                    world for the presentation.
//   poses / changes  what to draw: blended poses for the units the presentation lists, and which
//                    units appeared or disappeared since it last asked.
//
// The GDExtension (gdextension/gd_extension.cpp) only converts Godot arrays to and from the
// arguments here. Everything that decides anything is in this class or below it, so the headless
// runner and the tests drive exactly the code the game does.

#include <cstdint>
#include <span>
#include <vector>

#include "bridge/frame_clock.hpp"
#include "bridge/snapshot.hpp"
#include "simulation/simulation.hpp"

namespace rts::bridge {

struct FrameResult {
    int ticks = 0;          // ticks this advance ran
    uint32_t tick = 0;      // the simulation's tick now
    double fraction = 0.0;  // how far into the next tick the clock is
};

class Session {
public:
    explicit Session(Simulation& simulation);

    // Puts an order in the queue for the next tick. Returns how many of `entity_ids` it was
    // accepted for; 0 for a bad player, no units, an id that is not positive, or a position that
    // is not a number. The simulation judges the rest (a command type that does not exist,
    // ownership, resources, dead targets), the same way on every machine.
    size_t submit_command(uint8_t player_id, uint8_t command_type, std::span<const int32_t> entity_ids,
                          double x, double y, uint32_t extra);

    // Runs the ticks `real_seconds` bought and, if any ran, captures a snapshot of the result.
    FrameResult advance(double real_seconds);

    // Blended poses for `ids` at the clock's current fraction.
    void poses(std::span<const int32_t> ids, PresentedPoses& out);

    // A new match has started: normal speed, no half-run tick, no old snapshots or pending changes.
    void new_match();

    FrameClock& clock() { return clock_; }
    const FrameClock& clock() const { return clock_; }
    SnapshotHistory& snapshots() { return snapshots_; }
    Simulation& simulation() { return simulation_; }

private:
    Simulation& simulation_;
    FrameClock clock_;
    SnapshotHistory snapshots_;
};

}  // namespace rts::bridge
