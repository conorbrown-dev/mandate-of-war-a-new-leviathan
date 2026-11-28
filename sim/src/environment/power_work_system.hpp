#pragma once
// Environment: system "power_work". A unit sent to a station or line acts when it arrives, and
// gives up when it is sent elsewhere.
#include "ecs/component_manager.hpp"
#include "production/production_manager.hpp"
#include "simulation/order_state.hpp"
#include "simulation/power_grid.hpp"
#include "simulation/world_state.hpp"

namespace rts::environment {

struct PowerWorkSystemWorld {
    PowerGrid& grid;
    PowerWorkState& work;
    const ComponentManager& components;
    ProductionManager& production;   // a repair is paid for as it starts
    const OrderState& orders;
};

void power_work_system(const PowerWorkSystemWorld& w);

}  // namespace rts::environment
