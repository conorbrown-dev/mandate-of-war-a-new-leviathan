#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "simulation/number_types.hpp"
#include "simulation/layout_definition.hpp"

namespace rts {

// The widest theatre a saved game or a replay may ask for. The sight grids have 100 m cells, so
// their memory grows with the square of the side: about 60 MB a map at this size, and a terabyte
// at the 100,000 km a hand-made file could name. The game's menu goes to 80 km.
inline constexpr uint32_t kLargestTheaterKm = 200;

// What a match starts from, as plain data. mow_content reads the scenario files into
// these (src/content/scenario_loader.*) and Simulation::build_world turns them into the
// initial world in one fixed order. Nothing here is presentation: no names to display,
// no colours, no scene paths. See docs/architecture/scenario-format.md.

struct ScenarioLandmass {
    std::string id;
    Fixed center_x, center_y;
    Fixed width, height;
};

// Where an engineer first stands, found by search: just past the command post's gate,
// then rings of candidates around the spawn, taking the first that accepts a construction
// unit. The directions are in a fixed order, so the result is the same every time.
struct ScenarioEngineerSearch {
    Fixed gate_offset_m = Fixed::from_int(31);   // south of the post: half its footprint plus 10 m
    Fixed ring_step_m = Fixed::from_int(500);
    int rings = 8;
};

struct ScenarioAssault {
    Fixed min_x, min_y, max_x, max_y;   // the sector the briefing names
    int first_wave = 6;
    int wave_growth = 4;
    int max_wave = 24;
};

struct ScenarioSide {
    int faction = 0;
    bool is_ai = false;
    Fixed spawn_x, spawn_y;
    int engineer_type = 8;
    ScenarioEngineerSearch engineer_search;
    std::string ai_doctrine;     // AI sides only; empty means the default style
    std::string ai_difficulty;
    bool has_assault = false;
    ScenarioAssault assault;
};

struct ScenarioSite {
    enum class Kind : uint8_t { MATERIALS = 0, FUEL_DEPOT = 1 };
    uint32_t id = 0;
    Kind kind = Kind::MATERIALS;
    Fixed x, y;
    Amount amount;
    int owner = -1;   // who holds it when the match starts; -1 is nobody
};

struct ScenarioPort {
    uint32_t id = 0;
    Fixed quay_x, quay_y;
    Fixed berth_x, berth_y;
    Fixed entry_x, entry_y;
    int owner = -1;
};

struct ScenarioRoute {
    int faction = 0;
    int mode = 1;   // 1 road, 2 rail
    Fixed entry_x, entry_y;
    Fixed terminal_x, terminal_y;
};

struct ScenarioPowerNode {
    uint32_t id = 0;
    int kind = 1;   // 0 station, 1 junction, 2 load
    Fixed x, y;
    int owner = -1;
    Amount output_mw, demand_mw;
};

struct ScenarioPowerLine {
    uint32_t id = 0;
    uint32_t from = 0, to = 0;
    int kind = 0;   // 0 wood, 1 steel
    int owner = -1;
    std::vector<Fixed> via;   // x, y pairs between the two nodes
};

struct ScenarioVictory {
    std::string type;
    std::vector<uint32_t> key_sites;
    int required = 0;
    int hold_seconds = 0;
};

struct ScenarioDefinition {
    std::string id;
    Fixed world_width, world_height;
    std::vector<ScenarioLandmass> landmasses;     // exactly two today
    std::string terrain_path;                     // resolved by the loader; empty means flat
    Fixed terrain_scale = Fixed::one();
    Amount start_materials, start_fuel;           // what each side begins with
    Fixed reinforcement_zone_radius;          // the player's delivery zone once an airfield stands; 0 = none
    std::vector<ScenarioSide> sides;              // player first, then the AI
    std::vector<ScenarioSite> sites;
    std::vector<ScenarioPowerNode> power_nodes;
    std::vector<ScenarioPowerLine> power_lines;
    std::vector<ScenarioPort> ports;
    std::vector<ScenarioRoute> routes;
    bool forces_by_transport = false;
    bool ground_vehicles_burn_fuel = false;
    ScenarioVictory victory;
    LayoutDefinition layout;   // optional: roads, villages, buildings and feeders generated at the start
};

// Choices made by whoever starts the match, not by the scenario.
struct WorldBuildOptions {
    bool ai_assault = true;   // false holds the AI's army at home
};

} // namespace rts
