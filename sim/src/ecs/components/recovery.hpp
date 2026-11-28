#pragma once

#include "simulation/coord.hpp"
#include "ecs/entity.hpp"

namespace rts {

struct Recovered {
    Fixed x, y;
    Amount recovery_rate;
};

} // namespace rts
