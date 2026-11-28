#pragma once
// Environment: system "port_repairs". Engineers of the side that holds a port rebuild it, at a
// price in Materials. Rubble comes back into service once repair brings it back to the service health.
#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"
#include "production/production_manager.hpp"
#include "simulation/ports.hpp"

namespace rts::environment {

struct PortRepairWorld {
    PortNetwork& ports;
    ComponentManager& components;
    const EntityManager& entities;
    ProductionManager& production;
};

void port_repair_system(const PortRepairWorld& w);

}  // namespace rts::environment
