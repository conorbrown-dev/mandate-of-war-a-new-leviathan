#pragma once
// Logistics: what a return order does to a ship, an aircraft and anything else.

#include "combat/combat_manager.hpp"
#include "movement/movement_orders.hpp"
#include "production/production_manager.hpp"

namespace rts::air {

// What a return order reads and writes: the unit, its side's command post and its stores (a ship at
// a naval base is refuelled from them), and what moving it needs.
struct ReturnOrderWorld {
    movement::MovementWorld movement;
    CombatManager& combat;
    ProductionManager& production;
};

// Nothing for a unit with no side, or whose side has no command post. A ship is resupplied if it is
// within a naval base's reach; an aircraft makes for a place to land; any other unit goes to its
// command post, and stops there.
void return_unit(const ReturnOrderWorld& w, EntityId entity);

}  // namespace rts::air
