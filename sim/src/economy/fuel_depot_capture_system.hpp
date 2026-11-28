#pragma once
// Economy: system "fuel_depot_captures". A depot changes hands when the unit sent to it arrives;
// both sides are told by radio.
#include "ecs/component_manager.hpp"
#include "production/production_manager.hpp"
#include "simulation/order_state.hpp"
#include "simulation/presentation_events.hpp"
#include "simulation/world_state.hpp"

namespace rts::economy {

struct FuelDepotCaptureWorld {
    FuelState& fuel;
    ProductionManager& production;
    const ComponentManager& components;
    const OrderState& orders;
    presentation::RadioEventWorld radio;
};

void fuel_depot_capture_system(const FuelDepotCaptureWorld& w);

}  // namespace rts::economy
