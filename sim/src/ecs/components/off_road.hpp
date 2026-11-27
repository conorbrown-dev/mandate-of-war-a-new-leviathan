#pragma once

#include "simulation/coord.hpp"
#include "factions.hpp"

namespace rts {

struct OffRoadWear {
    Amount accumulated;          // each tick adds a few thousandths, however much has built up
    Fixed distance_traveled;     // metres
    UnitType unit_type = UnitType::ELITE_MAIN_BATTLE_TANK;
};

} // namespace rts
