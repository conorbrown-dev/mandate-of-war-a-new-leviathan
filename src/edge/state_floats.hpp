#pragma once

// A SimulationState in single precision, which is what the older network messages and replay
// snapshots are written in (sim/src/network/portable_snapshot). Outside the simulation only.

#include <vector>

#include "edge/numbers.hpp"
#include "simulation/simulation.hpp"

namespace rts::edge {

template <class Value>
std::vector<float> to_floats(const std::vector<Value>& values) {
    std::vector<float> out;
    out.reserve(values.size());
    for (const Value value : values) out.push_back(to_float(value));
    return out;
}

struct StateFloats {
    std::vector<float> positions_x, positions_y, velocities_x, velocities_y, health_current, health_max;

    explicit StateFloats(const SimulationState& state)
        : positions_x(to_floats(state.positions_x)), positions_y(to_floats(state.positions_y)),
          velocities_x(to_floats(state.velocities_x)), velocities_y(to_floats(state.velocities_y)),
          health_current(to_floats(state.health_current)), health_max(to_floats(state.health_max)) {}
};

}  // namespace rts::edge
