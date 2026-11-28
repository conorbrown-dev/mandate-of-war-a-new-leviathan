#pragma once
// Environment: orders to take, cut and repair parts of the power grid.
#include <string>

#include "ecs/component_manager.hpp"
#include "movement/movement_orders.hpp"
#include "production/construction_sites.hpp"
#include "production/production_manager.hpp"
#include "simulation/power_grid.hpp"
#include "simulation/world_state.hpp"

namespace rts::environment {

// What judging a power order reads.
struct PowerOrderView {
    const ComponentManager& components;
    construction::MapView map;
    const PowerGrid& grid;
    const ProductionManager& production;
};

// What giving one writes: the unit's one errand, and its move.
struct PowerCommandWorld {
    PowerOrderView view;
    movement::MovementWorld movement;
    FuelState& fuel;
    SiteState& sites;
    PowerWorkState& work;
};

bool power_work_point(const PowerOrderView& w, EntityId unit, PowerOrder order, uint32_t target, Fixed& x, Fixed& y);
std::string power_order_refusal(const PowerOrderView& w, EntityId unit, PowerOrder order, uint32_t target);
void order_power_work(const PowerCommandWorld& w, EntityId unit, uint32_t extra);

}  // namespace rts::environment
