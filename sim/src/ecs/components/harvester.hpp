#pragma once

#include <cstdint>

#include "simulation/number_types.hpp"
#include "ecs/entity.hpp"

namespace rts {

struct Harvester {
    EntityId node_id;
    uint32_t last_extraction_tick;
    Amount current_amount;
};

} // namespace rts
