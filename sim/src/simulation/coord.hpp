#pragma once

namespace rts {

// The scalar type of a position or distance in the order API added in S12.
//
// The legacy simulation is still in floating point, so for now this is float,
// and it is the ONE place that says so for this code. Stage D (S15 to S24)
// changes this alias to the fixed-point type and the compiler then shows every
// spot that needs a conversion. New code writes Coord, never float.
using Coord = float;

} // namespace rts
