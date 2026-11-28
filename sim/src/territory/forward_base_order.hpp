#pragma once
// Territory: what an order to install a forward base does.

#include "ecs/component_manager.hpp"
#include "ecs/components/territorial_control.hpp"
#include "production/production_manager.hpp"

namespace rts::territory {

// The unit's side pays and the installation starts assembling at the place. Nothing for a unit with
// no side, or a side that cannot pay.
void install_forward_base(const ComponentManager& components, ProductionManager& production,
                          TerritorialControlManager& territory, EntityId entity, Fixed x, Fixed y, InstallationType type);

}  // namespace rts::territory
