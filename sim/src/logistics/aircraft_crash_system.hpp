#pragma once
// Logistics: system "aircraft_crashes". A crashed aircraft leaves the match.
#include "units/unit_removal.hpp"

namespace rts::air {

void aircraft_crash_system(const units::UnitRemovalWorld& w);

}  // namespace rts::air
