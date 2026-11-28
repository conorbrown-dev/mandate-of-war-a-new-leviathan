#pragma once

#include <array>
#include <cstdint>
#include <map>

#include "simulation/number_types.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/entity.hpp"

namespace rts {

// Where a faction last saw each enemy. The player's map markers and the AI's
// planning both read this, so neither knows more than the other.
inline constexpr uint32_t kSightingMemoryTicks = 20 * 180;
// A friendly unit this close that can see the spot has checked it. Watching it
// from afar does not count: a unit that walks out of view was last seen on ground
// still in view.
inline constexpr Fixed kSightingCheckedMeters = Fixed::from_int(200);

struct Sighting {
    // Where it was, to the nearest 1/65536 of the place it was then.
    Fixed x;
    Fixed y;
    int unit_type = -1;
    uint32_t tick = 0;
    bool mobile = true;
    bool in_view = false;
};

using SightingLog = std::map<EntityId, Sighting>;
using FactionSightings = std::array<SightingLog, 3>;

} // namespace rts
