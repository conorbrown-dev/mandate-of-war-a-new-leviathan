#pragma once
// Transport: the single reinforcement delivery at an airfield: its orders and system
// "reinforcements".
#include "ecs/components/territorial_control.hpp"
#include "production/production_manager.hpp"
#include "simulation/reinforcement_delivery.hpp"
#include "simulation/scenario_definition.hpp"
#include "simulation/world_state.hpp"
#include "units/unit_roster.hpp"

namespace rts::transport {

bool configure_reinforcement_delivery(ReinforcementDelivery& delivery, const TerritorialControlManager& territory,
                                      Fixed radius, FactionId owner);
bool select_reinforcement_delivery_zone(ReinforcementDelivery& delivery, const TerritorialControlManager& territory,
                                        FactionId player, Fixed x, Fixed y);
bool request_reinforcement_delivery(ReinforcementDelivery& delivery, ProductionManager& production,
                                    const UnitRoster& roster, FactionId player);

struct ReinforcementSystemWorld {
    const DeliveryRule& rule;
    ReinforcementDelivery& delivery;
    const TerritorialControlManager& territory;
    const NavigationGrids& grids;
    units::SpawnWorld spawn;
};

void reinforcement_system(const ReinforcementSystemWorld& w);

}  // namespace rts::transport
