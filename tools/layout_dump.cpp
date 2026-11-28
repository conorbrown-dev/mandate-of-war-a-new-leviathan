// Prints the layout the scenario builder generates, as one `LAYOUT {json}` line in the same
// shape godot/project/capture_layout.gd prints for the layout the game produced, so
// tools/layout_report.py can compare two versions.
//   rts_layout_dump [scenario.json] [map_scale]
#include <cstdio>
#include <cstdlib>
#include <string>

#include "content/file_host_io.hpp"
#include "content/scenario_loader.hpp"
#include "edge/numbers.hpp"
#include "simulation/simulation.hpp"

int main(int argc, char** argv) {
    using namespace rts;
    content::install_file_host_io();
    const std::string path = argc > 1 ? argv[1] : "data/scenarios/broken_strait/scenario.json";
    const double scale = argc > 2 ? std::atof(argv[2]) : 1.0;
    ScenarioDefinition definition;
    if (const std::string problem = content::load_scenario(path, definition, scale); !problem.empty()) {
        std::fprintf(stderr, "cannot load %s: %s\n", path.c_str(), problem.c_str());
        return 2;
    }
    Simulation simulation;
    if (const std::string problem = simulation.build_world(definition); !problem.empty()) {
        std::fprintf(stderr, "cannot build the world: %s\n", problem.c_str());
        return 2;
    }
    std::printf("LAYOUT {\"roads\": [");
    bool first = true;
    for (const auto& segment : simulation.road_network().segments()) {
        std::printf("%s[%.2f, %.2f, %.2f, %.2f]", first ? "" : ", ", rts::edge::to_float(segment.start_x), rts::edge::to_float(segment.start_y),
                    rts::edge::to_float(segment.end_x), rts::edge::to_float(segment.end_y));
        first = false;
    }
    std::printf("], \"buildings\": [");
    first = true;
    for (const auto& building : simulation.layout().buildings) {
        std::printf("%s[%.2f, %.2f]", first ? "" : ", ", edge::to_float(building.x), edge::to_float(building.y));
        first = false;
    }
    std::printf("], \"building_count\": %zu, \"public_road_count\": %zu, \"feeder_count\": %u, \"power_nodes\": %zu, "
                "\"power_lines\": %zu, \"map_size_km\": %d}\n",
                simulation.layout().buildings.size(), simulation.road_network().segments().size(),
                simulation.layout().feeders_built, simulation.power_grid().nodes().size(),
                simulation.power_grid().lines().size(), definition.layout.map_size_km);
    return 0;
}
