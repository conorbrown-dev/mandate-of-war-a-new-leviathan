#pragma once
// Logistics: system "ferry_flights". A plane flown in, or sent home, flies the airfield approach,
// lands, taxis to a parking slot and is serviced; one with no airfield leaves the theatre.
#include "movement/movement_orders.hpp"
#include "simulation/terrain.hpp"
#include "spatial/spatial_grid.hpp"
#include "units/unit_removal.hpp"

namespace rts::air {

struct FerryFlightWorld {
    movement::MovementWorld movement;
    const Terrain& terrain;
    SpatialGrid& spatial;
    units::UnitRemovalWorld removal;
};

void ferry_flight_system(const FerryFlightWorld& w);

}  // namespace rts::air
