#pragma once
// Orders/movement: what a patrol order and a defend order do.

#include "combat/combat_manager.hpp"
#include "fog_of_war/sight.hpp"
#include "movement/movement_orders.hpp"

namespace rts::movement {

// Goes to the place and back, from where the unit stands, until it is given another order. Nothing
// for a unit with no place.
void patrol_unit(const MovementWorld& w, CombatManager& combat, EntityId entity, Fixed x, Fixed y);

// What a defend order reads besides what moving reads: what the unit's side can see.
struct DefendOrderWorld {
    MovementWorld movement;
    CombatManager& combat;
    fog::SightView sight;
};

// Holds a spot: the unit goes to it, or a little way from it toward the nearest enemy its side sees
// near it.
void defend_area(const DefendOrderWorld& w, EntityId entity, Fixed spot_x, Fixed spot_y);

}  // namespace rts::movement
