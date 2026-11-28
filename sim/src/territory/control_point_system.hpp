#pragma once
// Territory: system "control_points". While a control point battle is on, the living ground
// units are what take and hold its points.
#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"
#include "simulation/control_point_battle.hpp"

namespace rts::territory {

void control_point_system(ControlPointBattle& battle, const ComponentManager& components, const EntityManager& alive);

}  // namespace rts::territory
