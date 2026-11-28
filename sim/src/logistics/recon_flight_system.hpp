#pragma once
// Logistics: system "recon_flights". A recon plane flies to its point, flies legs round it while
// it has time, then leaves the way it came.
#include <cstdint>

#include "movement/movement_orders.hpp"
#include "units/unit_removal.hpp"

namespace rts::air {

struct ReconFlightWorld {
    movement::MovementWorld movement;
    units::UnitRemovalWorld removal;
    uint32_t tick;
};

void recon_flight_system(const ReconFlightWorld& w);

}  // namespace rts::air
