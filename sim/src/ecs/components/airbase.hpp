#pragma once

#include "ecs/entity.hpp"
#include "simulation/number_types.hpp"

namespace rts {

struct Airbase {
    Fixed x, y;
    int runway_capacity;
    int refuel_rate;
    int rearm_rate;
    Amount max_fuel;
    Amount current_fuel;
    Amount max_munitions;
    Amount current_munitions;
    bool runway_usable;
};

} // namespace rts
