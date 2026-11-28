#pragma once
// Production: what a requisition order does.

#include "ecs/component_manager.hpp"
#include "production/production_manager.hpp"

namespace rts::construction {

// Queues the requisition on the line of the unit's side. Nothing for a unit with no side, or a side
// with no line.
void requisition_unit(const ComponentManager& components, ProductionManager& production, EntityId entity,
                      Fixed x, Fixed y, UnitType type);

}  // namespace rts::construction
