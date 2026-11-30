#pragma once
// Environment: system "power_grid". Repairs go on, and each side's Power becomes what the grid
// delivers to it.
#include "production/production.hpp"
#include "simulation/power_grid.hpp"
#include "simulation/world_state.hpp"

namespace rts::environment {

void power_grid_system(PowerGrid& grid, ProductionState& production);

}  // namespace rts::environment
