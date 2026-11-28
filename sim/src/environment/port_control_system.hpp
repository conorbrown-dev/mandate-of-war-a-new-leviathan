#pragma once
// Environment: system "port_control". The living ground units at a quay decide who holds it.
#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"
#include "simulation/ports.hpp"

namespace rts::environment {

void port_control_system(PortNetwork& ports, const ComponentManager& components, const EntityManager& alive);

}  // namespace rts::environment
