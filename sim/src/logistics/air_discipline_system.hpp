#pragma once
// Logistics: system "air_discipline". A plane is sent home while it still has the fuel and
// airframe hours to get there.
#include "ecs/entity.hpp"
#include "movement/movement_orders.hpp"

namespace rts::air {

struct AirDisciplineWorld {
    movement::MovementWorld movement;   // turning for home is a move order
    const EntityManager& entities;
};

void air_discipline_system(const AirDisciplineWorld& w);

}  // namespace rts::air
