// Positive control for the negative compile test: must compile with mow_sim's own flags.
#include "mow/sim/fixed.hpp"

int mow_sim_negative_control_value() { return static_cast<int>(mow::sim::Fixed::one().raw() & 1); }
