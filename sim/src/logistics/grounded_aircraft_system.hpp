#pragma once
// Logistics: system "grounded_aircraft". An aircraft that is not flying is where logistics has it.
#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::air {

void grounded_aircraft_system(ComponentManager& components, const EntityManager& alive, SpatialGrid& spatial);

}  // namespace rts::air
