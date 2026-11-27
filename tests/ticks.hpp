#pragma once

// For tests that drive one system by hand: a system's update is one tick, so a test about a span
// of simulated time says it in milliseconds and calls the update once for each tick in it.
#include "mow/sim/ticks.hpp"

template <typename Step>
void for_ms(int milliseconds, Step&& step) {
    for (int tick = 0; tick < milliseconds / static_cast<int>(mow::sim::kTickMilliseconds); ++tick) step();
}
