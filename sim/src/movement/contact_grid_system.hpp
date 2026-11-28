#pragma once
// Orders/movement: system "contact_grid". Every few ticks it marks which sides stand in each
// coarse cell, which is how movement knows whether a road march is safe.

#include <cstdint>

#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"
#include "simulation/world_state.hpp"

namespace rts::movement {

bool near_enemy(const ContactGrid& contacts, Fixed x, Fixed y, FactionId faction);
void contact_grid_system(ContactGrid& contacts, const ComponentManager& components, const EntityManager& entities,
                         uint32_t tick);

}  // namespace rts::movement
