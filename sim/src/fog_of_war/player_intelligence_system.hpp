#pragma once
// FogOfWar: system "player_intelligence". While the observing side's record of enemy units is
// kept, a contact in sight refreshes its last-known position, and one that leaves sight becomes
// a stale record.
#include <cstdint>

#include "fog_of_war/sight.hpp"
#include "logistics/logistics.hpp"

namespace rts::fog {

void player_intelligence_system(LogisticsManager& logistics, const SightView& view, FactionId observer, uint32_t tick);

}  // namespace rts::fog
