#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "simulation/coord.hpp"
#include "simulation/layout_definition.hpp"

namespace rts {

// What a match starts from, as plain data. mow_content reads the scenario files into
// these (src/content/scenario_loader.*) and Simulation::build_world turns them into the
// initial world in one fixed order. Nothing here is presentation: no names to display,
// no colours, no scene paths. See docs/architecture/scenario-format.md.

struct ScenarioLandmass {
    std::string id;
    Coord center_x = 0, center_y = 0;
    Coord width = 0, height = 0;
};

// Where an engineer first stands, found by search: just past the command post's gate,
// then rings of candidates around the spawn, taking the first that accepts a construction
// unit. The directions are in a fixed order, so the result is the same every time.
struct ScenarioEngineerSearch {
    Coord gate_offset_m = 31;   // south of the post: half its footprint plus 10 m
    Coord ring_step_m = 500;
    int rings = 8;
};

struct ScenarioAssault {
    Coord min_x = 0, min_y = 0, max_x = 0, max_y = 0;   // the sector the briefing names
    int first_wave = 6;
    int wave_growth = 4;
    int max_wave = 24;
};

struct ScenarioSide {
    int faction = 0;
    bool is_ai = false;
    Coord spawn_x = 0, spawn_y = 0;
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
    Coord x = 0, y = 0;
    Coord amount = 0;
    int owner = -1;   // who holds it when the match starts; -1 is nobody
};

struct ScenarioPort {
    uint32_t id = 0;
    Coord quay_x = 0, quay_y = 0;
    Coord berth_x = 0, berth_y = 0;
    Coord entry_x = 0, entry_y = 0;
    int owner = -1;
};

struct ScenarioRoute {
    int faction = 0;
    int mode = 1;   // 1 road, 2 rail
    Coord entry_x = 0, entry_y = 0;
    Coord terminal_x = 0, terminal_y = 0;
};

struct ScenarioPowerNode {
    uint32_t id = 0;
    int kind = 1;   // 0 station, 1 junction, 2 load
    Coord x = 0, y = 0;
    int owner = -1;
    Coord output_mw = 0, demand_mw = 0;
};

struct ScenarioPowerLine {
    uint32_t id = 0;
    uint32_t from = 0, to = 0;
    int kind = 0;   // 0 wood, 1 steel
    int owner = -1;
    std::vector<Coord> via;   // x, y pairs between the two nodes
};

struct ScenarioVictory {
    std::string type;
    std::vector<uint32_t> key_sites;
    int required = 0;
    int hold_seconds = 0;
};

struct ScenarioDefinition {
    std::string id;
    Coord world_width = 0, world_height = 0;
    std::vector<ScenarioLandmass> landmasses;     // exactly two today
    std::string terrain_path;                     // resolved by the loader; empty means flat
    Coord terrain_scale = 1;
    Coord start_materials = 0, start_fuel = 0;    // what each side begins with
    Coord reinforcement_zone_radius = 0;          // the player's delivery zone once an airfield stands; 0 = none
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
