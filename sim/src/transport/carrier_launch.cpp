#include "transport/carrier_launch.hpp"

#include "ecs/components/aircraft.hpp"
#include "transport/transport_rules.hpp"

namespace rts::transport {

// Puts the side's cargo ship at the start of the port's sea lane, bound for its berth.
EntityId launch_cargo_ship(const LaunchWorld& w, FactionId faction, const Port& port) {
    const auto ship_type = cargo_ship_type(faction);
    if (!ship_type) return INVALID_ENTITY;
    const int spawned = units::create_unit_with_type(w.spawn, port.entry_x, port.entry_y, *ship_type, faction);
    if (spawned < 0) return INVALID_ENTITY;
    const auto ship = static_cast<EntityId>(spawned);
    movement::move_unit(w.movement, ship, port.berth_x, port.berth_y);
    return ship;
}

// Puts a side's cargo aircraft in the air at the west map edge, level with its destination,
// flying straight there. INVALID_ENTITY if it cannot.
EntityId launch_cargo_aircraft(const LaunchWorld& w, FactionId faction, Fixed x, Fixed y) {
    const auto cargo = cargo_aircraft_type(faction);
    if (!cargo) return INVALID_ENTITY;
    const int spawned = units::create_unit_with_type(w.spawn, w.movement.grids.ground.west_centre() - w.movement.grids.ground.cell_extent(), y, *cargo, faction);
    if (spawned < 0) return INVALID_ENTITY;
    const auto transport = static_cast<EntityId>(spawned);
    if (auto* aircraft = w.spawn.components.get_component<Aircraft>(transport)) {
        aircraft->status = Aircraft::Status::AIRBORNE;
        aircraft->mission = Aircraft::Mission::RECON;
        aircraft->max_airborne_ticks = 0;
        aircraft->fuel_consumption_rate = Amount::zero();
        aircraft->material_consumption_rate = Amount::zero();
    }
    movement::move_unit(w.movement, transport, x, y);
    return transport;
}

}  // namespace rts::transport
