#pragma once
// Orders/movement: system "separation". Pushes overlapping ground units apart, has a stopped one
// drive aside, and ends moves whose destination is already occupied. Runs after "movement".

#include "ecs/entity.hpp"
#include "movement/movement_orders.hpp"
#include "production/construction_sites.hpp"
#include "simulation/terrain.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::movement {

struct SeparationWorld {
    MovementWorld orders;
    const EntityManager& entities;
    SpatialGrid& spatial;
    const Terrain& terrain;
    construction::MapView map;
};

void separation_system(const SeparationWorld& w);

}  // namespace rts::movement
