#pragma once
// FogOfWar: system "vision_refresh". Every few ticks the sight grids are drawn again from every
// source of sight, each side's sightings and radar contacts are brought up to date and a side is
// told of hostile aircraft in its sky.
#include "fog_of_war/sight.hpp"
#include "simulation/presentation_events.hpp"
#include "simulation/terrain.hpp"
#include "simulation/world_state.hpp"

namespace rts::fog {

struct VisionRefreshWorld {
    SightState& sight;
    SightView view;                        // the same sight, as questions read it
    const Terrain& terrain;
    const MatchState& match;               // the sides with command posts keep sightings
    presentation::RadioEventWorld radio;   // and its tick is the tick
};

// Sizes both sight grids to the world, and takes their ground heights from the terrain.
void configure_sight_grids(SightState& sight, const TheaterState& theater);
void sample_sight_terrain(SightState& sight, const Terrain& terrain);
// Draws everything again now (begin_match does this at once).
void refresh_vision(const VisionRefreshWorld& w);
void vision_refresh_system(const VisionRefreshWorld& w);

}  // namespace rts::fog
