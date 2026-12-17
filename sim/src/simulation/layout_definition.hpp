#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "simulation/number_types.hpp"
#include "simulation/legacy_single.hpp"

namespace rts {

// How the starting world's public roads, villages, civilian buildings and village power
// feeders are generated (world_layout.cpp). All of it is data: nothing about the layout is
// decided in GDScript. Shares are whole percent or thousandths, so no number is parsed as a
// float. See docs/architecture/scenario-format.md.

struct LayoutBuildingType {
    std::string id;
    Fixed size_x, size_y, size_z;   // metres; the footprint is x by z
    int weight = 1;                             // how often it comes up among the types
    int zone = 1;                  // where in a village it stands: 0 the centre, higher farther out
    int max_per_village = 0;       // 0: no limit
    int min_village_count = 0;     // only in villages meant to hold at least this many buildings
};

struct LayoutCluster {
    Fixed center_x, center_y;
    Fixed spread_x, spread_y;
    int count = 0;
    uint32_t seed = 1;
};

struct LayoutDefinition {
    bool present = false;
    uint64_t seed = 7700;      // every random stream starts from this, the map size and its own number
    int map_size_km = 40;      // another map size is another layout
    // The scenario's map-size option, for the few rules that depend on it. Single precision, as those
    // rules take it: a scale such as 33/40 is no whole number of 65536ths, and the village spreads
    // (cut to tenths of a metre, which sets what the stream draws next) turn on its last places.
    legacy::Single map_scale = legacy::Single::from_int(1);

    // Public roads join the villages and the other places of note. Pairs are taken shortest
    // first, and a road is laid only where the way round on the roads already laid is more than
    // road_stretch_permille of the straight line, so there are no doubled or needless roads.
    int road_stretch_permille = 1600;
    Fixed road_merge_m = Fixed::from_int(900);   // a place this near another shares its road end
    int road_min_angle_deg = 35;                 // no two roads leave a place closer than this
    int road_bow_permille = 70;                  // how far a road curves, of its length
    Fixed road_bow_max_m = Fixed::from_int(250);
    Fixed road_min_length_m = Fixed::from_int(100);
    Fixed road_max_length_m = Fixed::from_int(9000);
    Fixed road_clearance_m = Fixed::from_int(6);    // buildings keep this far from a road's edge

    // Villages added to the authored towns.
    int settlements_per_km2_milli = 12;
    int max_settlements = 48;
    Fixed settlement_spacing_m = Fixed::from_int(1300);
    Fixed settlement_keep_clear_m = Fixed::from_int(1200);   // from bases, sites, depots, ports, stations and routes
    int landmass_edge_percent = 92;         // how much of a landmass villages may use
    Fixed spread_min_x = Fixed::from_int(220), spread_max_x = Fixed::from_int(650);
    Fixed spread_min_y = Fixed::from_int(200), spread_max_y = Fixed::from_int(600);
    int count_min = 6, count_max = 24;
    uint32_t first_generated_seed = 9000;

    // Buildings.
    Fixed building_keep_clear_m = Fixed::from_int(650);    // from bases, sites, depots, ports and stations
    Fixed corridor_keep_clear_m = Fixed::from_int(160);    // from the transport routes
    Fixed support_height_limit_m = Fixed::from_int(12);    // the ground under a footprint may vary this much
    int block_radius_permille = 320;        // blocked ground radius, of the larger footprint side
    // A village is a main street with a cross street and, if it needs them, back streets
    // parallel to the main one. Buildings stand in rows facing a street.
    Fixed street_setback_m = Fixed::from_int(10);   // road edge to building front
    Fixed building_gap_m = Fixed::from_int(16);     // between neighbours along a street
    Fixed block_depth_m = Fixed::from_int(200);     // between parallel streets
    int scale_min_permille = 820, scale_max_permille = 1160;

    // Power feeders: each village hangs off the nearest node of the grid by one line.
    uint32_t feeder_first_id = 500;
    Fixed feeder_max_length_m = Fixed::from_int(5000);
    Fixed feeder_min_length_m = Fixed::from_int(60);

    std::vector<LayoutBuildingType> building_types;
    std::vector<LayoutCluster> clusters;   // the authored towns, already scaled
};

// One generated civilian building, in the order it was placed. Scale and yaw are whole
// numbers (permille, and 65536ths of a turn) so the list is exact and hashable.
struct GeneratedBuilding {
    Fixed x, y;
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
    Fixed radius;
};

} // namespace rts
