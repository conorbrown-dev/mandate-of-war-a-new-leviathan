#pragma once

// Test shim for tests that think in frames of real time rather than ticks.
//
// The simulation no longer has a frame-time driver: it runs ticks (Simulation::step). A test
// that wants "a quarter of a second went by" says so here. Each call is one frame through a
// fresh frame clock at normal speed, so a frame longer than 250 ms is cut to 250 ms (five
// ticks) exactly as the game does, and a part of a tick is not carried to the next call.
// A test about the pacing itself uses bridge::FrameClock directly (test_frame_clock.cpp).

#include "bridge/frame_clock.hpp"

inline int frame_ms(rts::Simulation& simulation, double milliseconds) {
    rts::bridge::FrameClock clock(simulation);
    return clock.advance(milliseconds / 1000.0);
}
