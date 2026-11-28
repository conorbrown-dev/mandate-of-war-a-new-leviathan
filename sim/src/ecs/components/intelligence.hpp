#pragma once

#include <cstdint>

#include "simulation/number_types.hpp"
#include "ecs/entity.hpp"

namespace rts {

struct Intelligence {
    // Out of sight, a contact stays fresh this many ticks: ten seconds, fading a two-hundredth a
    // tick, and one tick more, which is when the float countdown reached nothing.
    static constexpr uint32_t kFreshTicks = 201;

    EntityId entity_id;
    Fixed last_x, last_y;
    uint32_t last_seen_tick;
    uint32_t fresh_ticks_left = 0;
    enum class Confidence {
        HIGH,
        MEDIUM,
        LOW
    } confidence = Confidence::HIGH;   // saved and hashed, so never left unset
    bool currently_observed;

    // How fresh it is, from 1 (just seen) to 0. On the last tick a trace is left.
    Amount freshness() const {
        if (fresh_ticks_left == 0) return Amount::zero();
        if (fresh_ticks_left == 1) return Amount::from_raw(1);
        return Amount::from_raw(std::int64_t{fresh_ticks_left - 1} * 5000);
    }
};

} // namespace rts
