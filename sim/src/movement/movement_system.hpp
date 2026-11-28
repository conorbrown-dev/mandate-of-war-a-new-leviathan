#pragma once
// Orders/movement: system "movement". For every unit with a place and a velocity, in id order:
// steer toward its move order (or round its orbit), take the tick's step, pay the step's fuel and
// off-road wear, and send a patrolling unit back the other way once it has arrived.

#include "ecs/entity.hpp"
#include "movement/movement_orders.hpp"
#include "production/production_manager.hpp"
#include "simulation/terrain.hpp"
#include "simulation/world_state.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::movement {

// Beside what a move order reads and writes (the next leg and a patrol's turn are orders).
struct MovementSystemWorld {
    MovementWorld orders;
    const EntityManager& entities;
    SpatialGrid& spatial;
    const Terrain& terrain;
    ProductionManager& production;   // each side's fuel store, which ground vehicles burn from
    FuelState& fuel;
    const ContactGrid& contacts;
};

void movement_system(const MovementSystemWorld& w);

}  // namespace rts::movement
