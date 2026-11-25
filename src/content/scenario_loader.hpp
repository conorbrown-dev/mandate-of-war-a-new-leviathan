#pragma once

#include <string>

#include "simulation/scenario_definition.hpp"

namespace rts::content {

// Reads a scenario (scenario.json and the files it names, relative to its own
// directory) into plain definition structs. `scale` is the map-size option: every
// position and size is multiplied by it and the terrain heights follow, exactly as
// main.gd's MapScale did before. Returns empty on success, or why it failed.
// See docs/architecture/scenario-format.md.
std::string load_scenario(const std::string& scenario_file, ScenarioDefinition& out, double scale = 1.0);

} // namespace rts::content
