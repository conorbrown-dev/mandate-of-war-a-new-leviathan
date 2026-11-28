#pragma once
// Economy: system "harvest". Every harvester draws on its site.
#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"
#include "production/production_manager.hpp"

namespace rts::economy {

void harvest_system(ProductionManager& production, ComponentManager& components, const EntityManager& alive);

}  // namespace rts::economy
