#include "territory/installations.hpp"
#include "transport/reinforcement_system.hpp"

#include "data/balance_rules.hpp"

namespace rts::transport {

// The zone's centre is one of the owner's airfields, never the place passed in.
bool configure_reinforcement_delivery(ReinforcementDelivery& delivery, const TerritoryState& territory,
                                      Fixed radius, FactionId owner) {
    Fixed field_x, field_y;
    const size_t airfield_count = territory::active_installation_count(territory, owner, InstallationType::AIRFIELD);
    if (airfield_count == 0 || !territory::active_installation_position(territory, owner, InstallationType::AIRFIELD, field_x, field_y)) {
        delivery.reject("AIRFIELD REQUIRED FOR REINFORCEMENTS");
        return false;
    }
    if (!delivery.configure(field_x, field_y, radius, owner)) return false;
    if (airfield_count == 1) return delivery.select_airfield(field_x, field_y);
    delivery.require_airfield_selection();
    return true;
}

bool select_reinforcement_delivery_zone(ReinforcementDelivery& delivery, const TerritoryState& territory,
                                        FactionId player, Fixed x, Fixed y) {
    if (player != delivery.owner()) return false;
    Fixed airfield_x, airfield_y;
    if (!territory::active_installation_position_near(territory, player, InstallationType::AIRFIELD, x, y,
                                                                    balance_rules().reinforcement.airfield_pick_reach, airfield_x, airfield_y)) {
        delivery.require_airfield_selection();
        return false;
    }
    return delivery.select_airfield(airfield_x, airfield_y);
}

bool request_reinforcement_delivery(ReinforcementDelivery& delivery, ProductionState& production,
                                    const UnitRoster& roster, FactionId player) {
    if (player != delivery.owner()) return false;
    const auto& package = delivery.package();
    const EntityId line = construction::faction_line(production, player);
    const auto storage = production.storages.find(line);
    const bool funded = storage != production.storages.end() &&
        storage->second.tactical.materials.current >= package.material_cost;
    if (!delivery.request(funded, !units::at_unit_cap(roster, player))) return false;
    return construction::deduct_faction_resources(production, player, package.material_cost, Amount::zero());
}

void reinforcement_system(const ReinforcementSystemWorld& w) {
    // The delivery opens by itself when its side has a completed airfield. Until then each tick
    // leaves it saying an airfield is required. Once it is open it is left alone, since
    // configuring it again would cancel a delivery under way.
    if (w.rule.enabled) {
        const ReinforcementDeliveryState state = w.delivery.state();
        if (state == ReinforcementDeliveryState::INACTIVE || state == ReinforcementDeliveryState::REJECTED) {
            configure_reinforcement_delivery(w.delivery, w.territory, w.rule.radius,
                                             static_cast<FactionId>(w.rule.faction));
        }
    }
    if (w.delivery.update()) {
        const auto& package = w.delivery.package();
        // Aircraft land at the selected airfield. Ground cargo deploys at a
        // deterministic egress point just beyond its runway footprint.
        const Fixed egress = balance_rules().reinforcement.deploy_egress;
        const Fixed deploy_x = w.delivery.selected_x();
        Fixed deploy_y = w.delivery.selected_y() + egress;
        if (!w.grids.ground.is_walkable(w.grids.ground.to_grid_x(deploy_x),
                                      w.grids.ground.to_grid_y(deploy_y))) {
            deploy_y = w.delivery.selected_y() - egress;
        }
        units::create_unit_with_type(w.spawn, deploy_x, deploy_y, package.unit_type, w.delivery.owner());
    }
}

}  // namespace rts::transport
