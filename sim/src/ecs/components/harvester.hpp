#pragma once

#include <cstdint>

#include "simulation/coord.hpp"
#include "ecs/entity.hpp"

namespace rts {

struct Harvester {
    EntityId node_id;
    Coord last_extraction_tick;
    Coord current_amount;
};

} // namespace rts
