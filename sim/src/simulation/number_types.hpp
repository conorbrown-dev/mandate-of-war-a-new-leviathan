#pragma once

// The simulation's number types under the names its rules use.
//
// Positions, speeds, distances and angles are Fixed (Angle for a heading); materials, fuel,
// supplies, costs, use rates, health and damage are Amount, in whole millionths; timers and
// progress are whole ticks. The rules take and give no floating point: a host converts at its own
// edge (src/edge/numbers.hpp), and the content layer turns the decimal text of the data files into
// these types in whole numbers (src/content/json/decimal.hpp).

#include "mow/sim/amount.hpp"
#include "mow/sim/fixed.hpp"
#include "mow/sim/ticks.hpp"
#include "mow/sim/trig.hpp"

namespace rts {

using Fixed = mow::sim::Fixed;
using Amount = mow::sim::Amount;

}  // namespace rts
