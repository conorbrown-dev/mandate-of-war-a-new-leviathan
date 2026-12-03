#pragma once
// Production: an engineer's list of builds. The simulation walks it to the site and places the
// order when it arrives.
#include <deque>

#include "movement/movement_orders.hpp"
#include "network/types.hpp"
#include "ecs/components/orders.hpp"
#include "production/construction_sites.hpp"

namespace rts::construction {

// What walking an engineer to its next build reads and writes: its list and its move.
struct EngineerOrderWorld {
    movement::MovementWorld movement;
    MapView map;   // the ground, for the build grid and the earthworks a site needs
};

bool start_engineer_build(const EngineerOrderWorld& w, EntityId engineer, PendingBuild& build);
// Whether a structure here would overlap one of these builds, or share a height sample with one while
// either needs earthworks. Every site is taken snapped to the build grid, as the order will be.
bool overlaps_builds(const MapView& map, const std::deque<PendingBuild>& waiting, uint8_t structure_type,
                     Fixed x, Fixed y);
// An ENGINEER_BUILD order as it enters the simulation. A structure's site is snapped to the build
// grid here, so the engineer walks to the snapped site.
void order_engineer_build(const EngineerOrderWorld& w, EntityId engineer, uint16_t build_type, Fixed x, Fixed y,
                          bool queued);
void drop_builds_on_new_order(ComponentManager& components, const InputCommand& cmd);

}  // namespace rts::construction
