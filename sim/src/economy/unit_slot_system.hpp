#pragma once
// Economy: system "unit_slots". Counts each side's living units, so the dead free their slots, and
// tells production how many more it may finish.
#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"
#include "production/production_manager.hpp"
#include "simulation/reinforcement_delivery.hpp"
#include "simulation/world_state.hpp"

namespace rts::economy {

struct UnitSlotWorld {
    UnitRoster& roster;
    const ComponentManager& components;
    const EntityManager& entities;
    const ReinforcementDelivery& reinforcement;
    const TransportState& transport;
    ProductionManager& production;
};

void unit_slot_system(const UnitSlotWorld& w);

}  // namespace rts::economy
