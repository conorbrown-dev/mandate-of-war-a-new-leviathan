#include "economy/fuel_depot_capture_system.hpp"

#include "data/balance_rules.hpp"
#include "ecs/components/faction.hpp"
#include "simulation/motion_math.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::economy {

void fuel_depot_capture_system(const FuelDepotCaptureWorld& w) {
    std::erase_if(w.fuel.captures, [&w](const FuelCapture& capture) {
        const auto depot = w.production.resource_nodes().find(capture.depot);
        const auto* position = w.components.get_component<Position>(capture.unit);
        const auto* faction = w.components.get_component<Faction>(capture.unit);
        const auto* health = w.components.get_component<Health>(capture.unit);
        if (depot == w.production.resource_nodes().end() || !position || !faction ||
            (health && health->is_dead)) return true;
        const Fixed depot_x = depot->second.x, depot_y = depot->second.y;
        if (motion::within(depot_x - position->x, depot_y - position->y, balance_rules().fuel.depot_capture_radius)) {
            // Both sides know this without sight: one is standing on the depot
            // and the other has just stopped receiving its fuel.
            const EntityId previous = w.production.fuel_depot_holder(capture.depot);
            if (previous != w.production.faction_storage(faction->faction_id)) {
                presentation::record_radio_event(w.radio, RadioEventKind::FUEL_DEPOT_SECURED, faction->faction_id, depot_x, depot_y,
                                   1, capture.depot);
                for (size_t side = 0; side < kSideCount && previous != INVALID_ENTITY; ++side) {
                    if (w.production.faction_storage(static_cast<FactionId>(side)) == previous) {
                        presentation::record_radio_event(w.radio, RadioEventKind::FUEL_DEPOT_LOST, static_cast<FactionId>(side), depot_x,
                                           depot_y, 1, capture.depot);
                    }
                }
            }
            w.production.assign_fuel_depot(capture.depot, w.production.faction_storage(faction->faction_id), true);
            return true;
        }
        const auto target = w.orders.move_targets.find(capture.unit);
        return target == w.orders.move_targets.end() ||
            !motion::within(depot_x - target->second.arrival.x, depot_y - target->second.arrival.y,
                            balance_rules().fuel.depot_capture_radius);
    });

}

}  // namespace rts::economy
