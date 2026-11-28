#pragma once

#include "simulation/coord.hpp"
#include "ecs/entity.hpp"

namespace rts {

struct Intelligence {
    EntityId entity_id;
    Coord last_x, last_y;
    uint32_t last_seen_tick;
    Coord freshness;
    enum class Confidence {
        HIGH,
        MEDIUM,
        LOW
    } confidence = Confidence::HIGH;   // saved and hashed, so never left unset
    bool currently_observed;
};

} // namespace rts
