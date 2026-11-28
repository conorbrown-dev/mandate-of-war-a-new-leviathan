#pragma once

#include "ecs/entity.hpp"
#include "simulation/number_types.hpp"

namespace rts {

struct NavalVessel {
    Fixed x, y;
    Amount fuel;
    Amount max_fuel;
    Amount fuel_consumption_rate;   // per second
    bool is_stranded;
};

} // namespace rts
