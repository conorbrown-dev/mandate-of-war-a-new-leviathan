#pragma once
// Territory: zones. Nothing in a match makes or advances one; the rules are kept for the tests
// that stage them.

#include "ecs/components/territorial_control.hpp"
#include "simulation/number_types.hpp"

namespace rts::territory {

void assign_zone(TerritoryState& state, Fixed x, Fixed y, Fixed radius, ZoneType zone_type, FactionId faction);
bool can_progress_to(ZoneType from, ZoneType to);
Amount zone_progress_rate(ZoneType zone, FactionId faction);

}  // namespace rts::territory
