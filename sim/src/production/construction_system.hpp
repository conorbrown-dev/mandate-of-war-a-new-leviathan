#pragma once
// Production: system "construction". What the lines finished this tick enters the world, in the
// order they finished: earthworks level their pad, structures block their ground and start to
// watch and draw power, and units appear (an aircraft from beyond the map, on its way in).
#include "ecs/components/territorial_control.hpp"
#include "movement/movement_orders.hpp"
#include "production/production.hpp"
#include "simulation/power_grid.hpp"
#include "simulation/terrain.hpp"
#include "simulation/world_state.hpp"
#include "units/unit_roster.hpp"

namespace rts::construction {

struct ConstructionWorld {
    ProductionState& production;
    SiteState& sites;                         // earthworks done clear a claim's flag
    Terrain& terrain;
    SightState& sight;                        // a finished structure watches
    PowerGrid& power;
    TerritoryState& territory;     // a finished airfield is an installation
    units::SpawnWorld spawn;
    movement::MovementWorld movement;         // its grids are blocked under a structure
};

void construction_system(const ConstructionWorld& w);

}  // namespace rts::construction
