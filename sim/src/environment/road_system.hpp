#pragma once
// Environment: roads. The system finishes roads under construction; the rules beside it are the
// road order's.

#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"
#include "pathfinding/pathfinding.hpp"
#include "production/construction_sites.hpp"
#include "production/production_manager.hpp"
#include "simulation/road_network.hpp"

namespace rts::environment {

// What a road order reads and writes.
struct RoadOrderWorld {
    const EntityManager& entities;
    const ComponentManager& components;
    construction::MapView map;
    ProductionManager& production;
    RoadNetwork& roads;
};

std::int64_t half_cell_steps(Fixed length, Fixed cell);
bool validate_road_placement(const construction::MapView& map, Fixed start_x, Fixed start_y, Fixed end_x, Fixed end_y);
bool queue_road(const RoadOrderWorld& w, EntityId engineer, FactionId owner, Fixed start_x, Fixed start_y, Fixed end_x,
                Fixed end_y);
void apply_completed_road(Pathfinding& ground, const RoadSegment& segment);

// System "roads".
void road_system(RoadNetwork& roads, Pathfinding& ground);

}  // namespace rts::environment
