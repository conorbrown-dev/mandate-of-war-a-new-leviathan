#pragma once

#include <optional>

#include "ecs/entity.hpp"
#include "simulation/coord.hpp"

namespace rts {

struct Aircraft {
    Coord x, y;   // its place, as Position has it: converted with the positions
    Amount fuel;
    Amount max_fuel;
    Amount fuel_consumption_rate;       // per second
    Amount material;
    Amount max_material;
    Amount material_consumption_rate;   // per second
    Amount ammunition;
    Amount max_ammunition;
    Fixed cruise_speed;            // metres a second
    uint32_t airborne_ticks;
    uint32_t max_airborne_ticks;   // 0: no limit
    Fixed range;
    enum class Status {
        ON_GROUND,
        QUEUED_FOR_TAKEOFF,
        TAKING_OFF,
        AIRBORNE,
        RETURNING,
        QUEUED_FOR_LANDING,
        LANDING,
        RECOVERING,
        CRASHED
    } status;
    enum class Mission {
        PATROL,
        INTERCEPT,
        RECON,
        REFUEL
    } mission;
    enum class Type {
        CONVENTIONAL,
        VTOL
    } type;
    EntityId target_base;
    EntityId closest_recovery_facility;
    Amount predicted_return_energy;     // Amount::max() when there is no way home
    Amount predicted_return_material;
    // The estimated flight home in milliseconds (the single-precision figure, held exactly);
    // unset when there is no way home.
    std::optional<Fixed> predicted_return_time_ms;
    bool safe_return;
    int queue_slot;
};

} // namespace rts
