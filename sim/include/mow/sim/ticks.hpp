#pragma once
// Simulation time. Time inside mow_sim is a count of ticks and nothing else:
// no wall clock, no frame delta. Changing these constants changes every golden hash.
#include <cstdint>

namespace mow::sim {

using Tick = std::uint32_t;

inline constexpr std::uint32_t kTicksPerSecond = 20;
inline constexpr std::uint32_t kTickMilliseconds = 1000 / kTicksPerSecond;
static_assert(kTickMilliseconds * kTicksPerSecond == 1000, "tick length must divide a second exactly");

}  // namespace mow::sim
