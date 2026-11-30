#pragma once
// FogOfWar: system "player_intelligence". While the observing sides' records of enemy units are
// kept, a contact in sight refreshes its last-known position, and one that leaves sight becomes
// a stale record.
//
// A unit has at most one record, so at most two sides observe, and a unit is observed by the
// observer that is not its own side. With two observers, a unit of the third side (which no
// shipped two-player scenario has) would be watched by both, and neither records it: a record
// must never be one that the other side's sight made.
#include <cstdint>

#include "fog_of_war/sight.hpp"
#include "logistics/logistics.hpp"

namespace rts::fog {

// `observers`: a bit for each observing side (1 << FactionId), one or two of them.
void player_intelligence_system(const air::LogisticsWorld& logistics, const SightView& view, uint8_t observers, uint32_t tick);

}  // namespace rts::fog
