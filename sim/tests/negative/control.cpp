// Positive control for the negative compile test: must compile with mow_sim's own flags.
#include "mow/sim/fixed.hpp"
#include "util/host_io.hpp"

int mow_sim_negative_control_value() {
    // What log_message must keep accepting (the logs_* files next to this one must not compile).
    enum class Kind : unsigned char { ONE };
    rts::log_message("%d %u %.2f %s %p %d\n", 1, 2u, 3.0, "four", static_cast<const void*>(nullptr),
                     static_cast<int>(Kind::ONE));
    rts::log_message("nothing to format\n");
    return static_cast<int>(mow::sim::Fixed::one().raw() & 1);
}
