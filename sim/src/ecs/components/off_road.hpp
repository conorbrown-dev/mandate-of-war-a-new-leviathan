#pragma once

#include "simulation/coord.hpp"
#include "factions.hpp"

namespace rts {

struct OffRoadWear {
    Coord accumulated = 0.0f;
    Coord distance_traveled = 0.0f;
    UnitType unit_type = UnitType::ELITE_MAIN_BATTLE_TANK;
};

} // namespace rts
