#pragma once

// A test's figures as the simulation takes positions and lengths: the number at single precision,
// to the nearest 1/65536, which is what the tests' float arguments always became.

#include "simulation/coord.hpp"

inline rts::Fixed fx(float value) { return rts::to_fixed(value); }
