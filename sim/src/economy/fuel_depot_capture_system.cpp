#include "economy/fuel_depot_capture_system.hpp"

#include "data/balance_rules.hpp"
#include "ecs/components/faction.hpp"
#include "simulation/motion_math.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::economy {

void fuel_depot_capture_system(const FuelDepotCaptureWorld& w) {
    std::erase_if(w.fuel.captures, [&w](const FuelCapture& capture) {
        const auto depot = w.production.resource_nodes.find(capture.depot);
        const auto* position = w.components.get_component<Position>(capture.unit);
        const auto* faction = w.components.get_component<Faction>(capture.unit);
        const auto* health = w.components.get_component<Health>(capture.unit);
        if (depot == w.production.resource_nodes.end() || !position || !faction ||
            (health && health->is_dead)) return true;
        const Fixed depot_x = depot->second.x, depot_y = depot->second.y;
        if (motion::within(depot_x - position->x, depot_y - position->y, balance_rules().fuel.depot_capture_radius)) {
            // Both sides know this without sight: one is standing on the depot
            // and the other has just stopped receiving its fuel.
            const EntityId previous = economy::fuel_depot_holder(w.production, capture.depot);
            if (previous != construction::faction_storage(w.production, faction->faction_id)) {
                presentation::record_radio_event(w.radio, RadioEventKind::FUEL_DEPOT_SECURED, faction->faction_id, depot_x, depot_y,
                                   1, capture.depot);
                for (size_t side = 0; side < kSideCount && previous != INVALID_ENTITY; ++side) {
                    if (construction::faction_storage(w.production, static_cast<FactionId>(side)) == previous) {
                        presentation::record_radio_event(w.radio, RadioEventKind::FUEL_DEPOT_LOST, static_cast<FactionId>(side), depot_x,
                                           depot_y, 1, capture.depot);
                    }
                }
            }
            economy::connect_depot(w.production, capture.depot, construction::faction_storage(w.production, faction->faction_id), true);
            return true;
        }
        const auto* target = w.components.get_component<MoveTarget>(capture.unit);
        return !target ||
            !motion::within(depot_x - target->arrival.x, depot_y - target->arrival.y,
                            balance_rules().fuel.depot_capture_radius);
    });

}

}  // namespace rts::economy
