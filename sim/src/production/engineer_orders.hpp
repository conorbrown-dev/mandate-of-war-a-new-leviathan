#pragma once
// Production: an engineer's list of builds. The simulation walks it to the site and places the
// order when it arrives.
#include <deque>

#include "movement/movement_orders.hpp"
#include "network/types.hpp"
#include "ecs/components/orders.hpp"

namespace rts::construction {

// What walking an engineer to its next build reads and writes: its list and its move.
struct EngineerOrderWorld {
    movement::MovementWorld movement;
};

bool start_engineer_build(const EngineerOrderWorld& w, EntityId engineer, PendingBuild& build);
bool overlaps_builds(const Pathfinding& ground, const std::deque<PendingBuild>& waiting, uint8_t structure_type,
                     Fixed x, Fixed y, Fixed slack);
void order_engineer_build(const EngineerOrderWorld& w, EntityId engineer, uint16_t build_type, Fixed x, Fixed y,
                          bool queued, Fixed command_step);
void drop_builds_on_new_order(ComponentManager& components, const InputCommand& cmd);

}  // namespace rts::construction
