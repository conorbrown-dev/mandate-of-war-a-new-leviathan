#pragma once

#include "simulation/number_types.hpp"
#include "ecs/entity.hpp"

namespace rts {

struct Recovered {
    Fixed x, y;
    Amount recovery_rate;
};

} // namespace rts
