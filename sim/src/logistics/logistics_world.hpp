#pragma once
// What logistics' rules read and write: the components and logistics' own state.

#include "ecs/component_manager.hpp"
#include "logistics/logistics_state.hpp"

namespace rts::air {

struct LogisticsWorld {
    ComponentManager& components;
    LogisticsState& state;
};

}  // namespace rts::air
