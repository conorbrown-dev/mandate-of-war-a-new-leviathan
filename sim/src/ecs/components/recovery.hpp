#pragma once

#include "simulation/coord.hpp"
#include "ecs/entity.hpp"

namespace rts {

struct Recovered {
    Coord x, y;
    Coord recovery_rate;
};

} // namespace rts
