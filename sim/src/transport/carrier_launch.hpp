#pragma once
// Transport: the real, unarmed carriers that bring deliveries and fuel in.
#include "movement/movement_orders.hpp"
#include "simulation/ports.hpp"
#include "units/unit_roster.hpp"

namespace rts::transport {

// What launching a carrier writes: the unit itself and its move.
struct LaunchWorld {
    units::SpawnWorld spawn;
    movement::MovementWorld movement;
};

EntityId launch_cargo_ship(const LaunchWorld& w, FactionId faction, const Port& port);
EntityId launch_cargo_aircraft(const LaunchWorld& w, FactionId faction, Fixed x, Fixed y);

}  // namespace rts::transport
