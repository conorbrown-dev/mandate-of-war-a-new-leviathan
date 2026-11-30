#include "territory/installations.hpp"
#include "economy/fuel_shipment_system.hpp"

#include "data/balance_rules.hpp"
#include "ecs/components/faction.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/number_types.hpp"
#include "simulation/transport_timing.hpp"
#include "units/unit_roster.hpp"

namespace rts::economy {

void fuel_shipment_system(const FuelShipmentWorld& w) {
    std::erase_if(w.fuel.shipments, [&w](FuelShipment& shipment) {
        auto& reason = w.fuel.reasons[static_cast<size_t>(shipment.faction)];
        const auto* position = w.removal.components.get_component<Position>(shipment.transport);
        if (!position || units::is_dead(w.removal.components, shipment.transport)) {
            reason = shipment.port_id != 0 ? "FUEL SHIPMENT SUNK" : "FUEL SHIPMENT SHOT DOWN";
            if (shipment.port_id != 0) ++w.transport.ships_lost[static_cast<size_t>(shipment.faction)];
            return true;
        }
        if (shipment.port_id != 0) {
            const Port* port = w.ports.port(shipment.port_id);
            if (!port) return true;
            const auto distance = legacy::Single::from_fixed(motion::length(
                transport::single_rounded(port->berth_x) - position->x,
                transport::single_rounded(port->berth_y) - position->y));
            const auto* ship = w.removal.components.get_component<UnitData>(shipment.transport);
            const auto berth_reach = legacy::Single::from_fixed(balance_rules().ports.berth_radius);
            shipment.remaining_ticks = transport::estimate_ticks(distance - berth_reach, transport::speed_at_least_one(
                ship ? legacy::Single::from_fixed(ship->speed) : transport::single_whole(20)));
            // The ship waits at the berth until its side holds the port.
            if (distance > berth_reach || port->owner != static_cast<int>(shipment.faction) || port->destroyed) return false;
            units::destroy_unit(w.removal, shipment.transport);
            economy::update_storage(w.production, construction::faction_storage(w.production, shipment.faction), Amount::zero(), balance_rules().fuel.shipment_load);
            reason = "FUEL SHIPMENT DELIVERED";
            return true;
        }
        const auto distance = legacy::Single::from_fixed(motion::length(
            shipment.x - position->x, shipment.y - position->y));
        const auto* data = w.removal.components.get_component<UnitData>(shipment.transport);
        const auto landing = legacy::Single::from_fixed(balance_rules().fuel.shipment_landing_radius);
        shipment.remaining_ticks = transport::estimate_ticks(distance - landing, transport::speed_at_least_one(
            data ? legacy::Single::from_fixed(data->speed) : transport::single_whole(90)));
        if (distance > landing) return false;
        // Landed: the aircraft is unloaded and leaves the theatre.
        units::destroy_unit(w.removal, shipment.transport);
        if (territory::active_installation_count(w.territory, shipment.faction, InstallationType::AIRFIELD) == 0) {
            reason = "FUEL SHIPMENT LOST // NO AIRFIELD";
            return true;
        }
        economy::update_storage(w.production, construction::faction_storage(w.production, shipment.faction), Amount::zero(), balance_rules().fuel.shipment_load);
        reason = "FUEL SHIPMENT DELIVERED";
        return true;
    });
}

}  // namespace rts::economy
