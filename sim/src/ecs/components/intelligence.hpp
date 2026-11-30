#pragma once

#include <cstdint>

#include "simulation/number_types.hpp"
#include "ecs/entity.hpp"
#include "ecs/components/factions.hpp"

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
    // The side whose record this is. No other side may be shown it.
    FactionId observer = FactionId::ELITE_PRECISION;

    // The observer is saved in the same number as the confidence, above its four low bits, so
    // that a record of side 0 (the only kind a one-player match keeps) is the bytes it was.
    uint32_t saved_confidence() const {
        return static_cast<uint32_t>(confidence) | (static_cast<uint32_t>(observer) << 4);
    }
    bool restore_confidence(uint32_t saved) {
        if ((saved & 0xFu) > 2 || (saved >> 4) > static_cast<uint32_t>(FactionId::INDUSTRIAL_EXPERIMENTAL)) return false;
        confidence = static_cast<Confidence>(saved & 0xFu);
        observer = static_cast<FactionId>(saved >> 4);
        return true;
    }

    // How fresh it is, from 1 (just seen) to 0. On the last tick a trace is left.
    Amount freshness() const {
        if (fresh_ticks_left == 0) return Amount::zero();
        if (fresh_ticks_left == 1) return Amount::from_raw(1);
        return Amount::from_raw(std::int64_t{fresh_ticks_left - 1} * 5000);
    }
};

} // namespace rts
