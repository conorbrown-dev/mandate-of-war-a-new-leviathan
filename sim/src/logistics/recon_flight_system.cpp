#include "logistics/recon_flight_system.hpp"

#include <array>
#include <vector>

#include "data/balance_rules.hpp"
#include "ecs/command_buffer.hpp"
#include "simulation/motion_math.hpp"
#include "spatial/spatial_grid.hpp"
#include "units/unit_roster.hpp"

namespace rts::air {

void recon_flight_system(const ReconFlightWorld& w) {
    const AirRules& air = balance_rules().air;
    const Fixed map_edge = w.movement.grids.ground.west_centre();
    CommandBuffer finished;   // flight plans over, taken off after the walk
    // Ascending id. A plane ended since the last run still has its flight plan, until here.
    for (const EntityId plane : w.movement.components.view<ReconFlight>()) {
        ReconFlight& flight = *w.movement.components.get_component<ReconFlight>(plane);
        const auto* position = w.movement.components.get_component<Position>(plane);
        if (!position || units::is_dead(w.movement.components, plane)) {
            finished.remove<ReconFlight>(plane);
            continue;
        }
        if (flight.leaving) {
            if (position->x <= map_edge + w.movement.grids.ground.cell_extent()) {
                units::destroy_unit(w.removal, plane);
                finished.remove<ReconFlight>(plane);
            }
            continue;
        }
        if (!flight.on_station) {
            if (!motion::within(flight.x - position->x, flight.y - position->y, air.recon_station_radius)) continue;
            flight.on_station = true;
            flight.next_leg_tick = w.tick;
        }
        if (flight.loiter_ticks_left > 0) --flight.loiter_ticks_left;
        if (flight.loiter_ticks_left == 0) {
            flight.leaving = true;
            movement::move_unit(w.movement, plane, map_edge, position->y);
        } else if (w.tick >= flight.next_leg_tick) {
            constexpr std::array<std::array<int, 2>, 4> kLegs{{{1, 0}, {0, 1}, {-1, 0}, {0, -1}}};
            const auto& leg = kLegs[static_cast<size_t>(flight.leg++ % 4)];
            movement::move_unit(w.movement, plane, flight.x + Fixed::from_int(air.recon_leg_meters * leg[0]),
                      flight.y + Fixed::from_int(air.recon_leg_meters * leg[1]));
            flight.next_leg_tick = w.tick + air.recon_leg_ticks;
        }
    }
    finished.apply(w.movement.components);
}

}  // namespace rts::air
