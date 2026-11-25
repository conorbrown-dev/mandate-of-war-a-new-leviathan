#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "simulation/coord.hpp"

namespace rts {

// How the starting world's public roads, villages, civilian buildings and village power
// feeders are generated (world_layout.cpp). All of it is data: nothing about the layout is
// decided in GDScript. Shares are whole percent or thousandths, so no number is parsed as a
// float. See docs/architecture/scenario-format.md.

struct LayoutBuildingType {
    std::string id;
    Coord size_x = 0, size_y = 0, size_z = 0;   // metres; the footprint is x by z
    int weight = 1;                             // how often it comes up among the types
};

struct LayoutCluster {
    Coord center_x = 0, center_y = 0;
    Coord spread_x = 0, spread_y = 0;
    int count = 0;
    uint32_t seed = 1;
};

struct LayoutDefinition {
    bool present = false;
    uint64_t seed = 7700;      // every random stream starts from this, the map size and its own number
    int map_size_km = 40;      // another map size is another layout
    Coord map_scale = 1;       // the scenario's map-size option, for the few rules that depend on it

    // Public roads: each point is linked to its nearest neighbours by straight roads on
    // land; the shortest links that join separate groups are built, then some of the rest.
    int road_neighbours = 5;
    Coord road_min_length_m = 100;
    Coord road_max_length_m = 9000;
    int road_extra_share_percent = 20;
    Coord road_clearance_m = 40;   // buildings keep this far from a road

    // Villages added to the authored towns.
    int settlements_per_km2_milli = 12;
    int max_settlements = 48;
    Coord settlement_spacing_m = 1300;
    Coord settlement_keep_clear_m = 1200;   // from bases, sites, depots, ports, stations and routes
    int landmass_edge_percent = 92;         // how much of a landmass villages may use
    Coord spread_min_x = 220, spread_max_x = 650;
    Coord spread_min_y = 200, spread_max_y = 600;
    int count_min = 6, count_max = 24;
    uint32_t first_generated_seed = 9000;

    // Buildings.
    Coord building_keep_clear_m = 650;      // from bases, sites, depots, ports and stations
    Coord corridor_keep_clear_m = 160;      // from the transport routes
    Coord support_height_limit_m = 12;      // the ground under a footprint may vary this much
    int block_radius_permille = 320;        // blocked ground radius, of the larger footprint side
    int attempts_per_building = 24;
    int scale_min_permille = 820, scale_max_permille = 1160;

    // Power feeders: each village hangs off the nearest node of the grid by one line.
    uint32_t feeder_first_id = 500;
    Coord feeder_max_length_m = 5000;
    Coord feeder_min_length_m = 60;

    std::vector<LayoutBuildingType> building_types;
    std::vector<LayoutCluster> clusters;   // the authored towns, already scaled
};

// One generated civilian building, in the order it was placed. Scale and yaw are whole
// numbers (permille, and 65536ths of a turn) so the list is exact and hashable.
struct GeneratedBuilding {
    Coord x = 0, y = 0;
    uint8_t type = 0;
    uint16_t scale_permille = 1000;
    uint16_t yaw_turns = 0;
};

// What the generator made, kept as world state so the presentation reads it back instead
// of generating its own.
struct LayoutState {
    std::vector<GeneratedBuilding> buildings;
    uint32_t villages_generated = 0;
    uint32_t roads_built = 0;
    uint32_t feeders_built = 0;
    std::vector<uint32_t> feeder_ids;   // each feeder's node id, which is also its line's id
};

// Who the scenario put on the map, for the presentation to find them: each side's base and
// engineer, in the order of the scenario's sides (player first).
struct WorldSummary {
    int faction[2] = {0, 1};
    uint32_t base[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
    uint32_t engineer[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
    bool built = false;
};

// The rule that opens a side's reinforcement delivery: the first time the side has a completed
// airfield, its delivery zone is configured (until then the delivery says an airfield is
// required). A scenario without a radius has no such rule.
struct DeliveryRule {
    bool enabled = false;
    int faction = 0;
    Coord radius = 0;
};

} // namespace rts
