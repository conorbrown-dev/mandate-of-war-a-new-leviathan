// Negative compile test: this file MUST NOT compile. A Amount passed to a printf-style function
// prints garbage, so log_message refuses it. Do not "fix" it. See sim/CMakeLists.txt.
#include "mow/sim/amount.hpp"
#include "mow/sim/fixed.hpp"
#include "util/host_io.hpp"

void mow_sim_negative_logs_amount() { rts::log_message("%lld\n", mow::sim::Amount::one()); }
