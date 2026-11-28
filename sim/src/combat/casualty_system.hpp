#pragma once
// Combat: system "casualties". Everything the shooting left with no health leaves the match, in
// the order the entities are held, before anything later in the tick counts or sees it.
#include "units/unit_removal.hpp"

namespace rts::combat {

void casualty_system(const units::UnitRemovalWorld& w);

}  // namespace rts::combat
