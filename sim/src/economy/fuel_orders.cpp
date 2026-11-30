#include "territory/installations.hpp"
#include "economy/fuel_orders.hpp"

#include "data/balance_rules.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/number_types.hpp"
#include "simulation/transport_timing.hpp"
#include "spatial/spatial_grid.hpp"
#include "units/unit_roster.hpp"

namespace rts::economy {

const FuelShipment* fuel_shipment(const FuelState& fuel, FactionId faction) {
    for (const auto& shipment : fuel.shipments) {
        if (shipment.faction == faction) return &shipment;
    }
    return nullptr;
}

// Empty when the side can order a fuel shipment now, else why not.
std::string fuel_shipment_refusal(const FuelOrderView& view, FactionId player, bool by_sea) {
    if (fuel_shipment(view.fuel, player)) return "FUEL SHIPMENT ALREADY INBOUND";
    Fixed x, y;
    if (!by_sea && !territory::active_installation_position(view.transport.territory, player, InstallationType::AIRFIELD, x, y)) {
        return "AIRFIELD REQUIRED FOR FUEL SHIPMENTS";
    }
    const auto storage = view.transport.production.storages.find(construction::faction_storage(view.transport.production, player));
    if (storage == view.transport.production.storages.end()) return "NO FUEL STORE";
    const auto& funds = storage->second.tactical;
    if (by_sea) {
        if (!transport::cargo_ship_type(player)) return "NO CARGO SHIP";
        if (view.transport.ports.owned_by(static_cast<int>(player)).empty()) return "NO PORT HELD";
        if (view.transport.ports.usable_by(static_cast<int>(player)).empty()) return "PORT DESTROYED";
        if (transport::choose_port(view.transport, player) == 0) return "SEA LANE CONTESTED";
    }
    if (funds.fuel.capacity - funds.fuel.current < balance_rules().fuel.shipment_load) return "FUEL STORAGE FULL";
    if (!by_sea && !transport::cargo_aircraft_type(player)) return "NO CARGO AIRCRAFT";
    if (units::at_unit_cap(view.transport.roster, player)) return "UNIT CAP REACHED";
    if (funds.materials.current < balance_rules().fuel.shipment_material_cost) return "INSUFFICIENT MATERIALS";
    return {};
}

// A load by cargo aircraft to the side's airfield.
bool request_fuel_shipment(const FuelOrderWorld& w, FactionId player) {
    auto& reason = w.fuel.reasons[static_cast<size_t>(player)];
    if (fuel_shipment(w.fuel, player)) {
        reason = "FUEL SHIPMENT ALREADY INBOUND";
        return false;
    }
    Fixed field_x, field_y;
    if (!territory::active_installation_position(w.transport.territory, player, InstallationType::AIRFIELD, field_x, field_y)) {
        reason = "AIRFIELD REQUIRED FOR FUEL SHIPMENTS";
        return false;
    }
    const auto storage = w.production.storages.find(construction::faction_storage(w.production, player));
    if (storage == w.production.storages.end()) return false;
    const auto& funds = storage->second.tactical;
    if (funds.fuel.capacity - funds.fuel.current < balance_rules().fuel.shipment_load) {
        reason = "FUEL STORAGE FULL";
        return false;
    }
    const auto cargo = transport::cargo_aircraft_type(player);
    if (!cargo) {
        reason = "NO CARGO AIRCRAFT";
        return false;
    }
    if (units::at_unit_cap(w.transport.roster, player)) {
        reason = "UNIT CAP REACHED";
        return false;
    }
    if (funds.materials.current < balance_rules().fuel.shipment_material_cost ||
        !construction::deduct_faction_resources(w.production, player, balance_rules().fuel.shipment_material_cost, Amount::zero())) {
        reason = "INSUFFICIENT MATERIALS";
        return false;
    }
    // The cargo aircraft enters at the west map edge level with its airfield and
    // flies straight there, so anything under its path can shoot at it.
    const EntityId transport = transport::launch_cargo_aircraft(w.launch, player, field_x, field_y);
    if (transport == INVALID_ENTITY) {
        economy::update_storage(w.production, construction::faction_storage(w.production, player), balance_rules().fuel.shipment_material_cost, Amount::zero());
        reason = "UNIT CAP REACHED";
        return false;
    }
    const Fixed bound_x = transport::single_rounded(field_x), bound_y = transport::single_rounded(field_y);
    const uint32_t total = transport::estimate_ticks(
        legacy::Single::from_fixed(field_x) - transport::transport_entry_x(w.transport.map.grids.ground) - legacy::Single::from_fixed(balance_rules().fuel.shipment_landing_radius),
        legacy::Single::from_fixed(get_unit_prototypes().at(*cargo).speed));
    w.fuel.shipments.push_back({player, bound_x, bound_y, total, transport, total});
    reason = "FUEL SHIPMENT INBOUND";
    return true;
}

// The same load by cargo ship to a port the side holds (needs no airfield).
bool request_sea_fuel_shipment(const FuelOrderWorld& w, FactionId player) {
    auto& reason = w.fuel.reasons[static_cast<size_t>(player)];
    if (fuel_shipment(w.fuel, player)) {
        reason = "FUEL SHIPMENT ALREADY INBOUND";
        return false;
    }
    const auto storage = w.production.storages.find(construction::faction_storage(w.production, player));
    if (storage == w.production.storages.end()) return false;
    const auto& funds = storage->second.tactical;
    if (!transport::cargo_ship_type(player)) {
        reason = "NO CARGO SHIP";
        return false;
    }
    if (w.transport.ports.owned_by(static_cast<int>(player)).empty()) {
        reason = "NO PORT HELD";
        return false;
    }
    if (w.transport.ports.usable_by(static_cast<int>(player)).empty()) {
        reason = "PORT DESTROYED";
        return false;
    }
    const uint32_t port_id = transport::choose_port(w.transport, player);
    if (port_id == 0) {
        reason = "SEA LANE CONTESTED";
        return false;
    }
    if (funds.fuel.capacity - funds.fuel.current < balance_rules().fuel.shipment_load) {
        reason = "FUEL STORAGE FULL";
        return false;
    }
    if (units::at_unit_cap(w.transport.roster, player)) {
        reason = "UNIT CAP REACHED";
        return false;
    }
    if (funds.materials.current < balance_rules().fuel.shipment_material_cost ||
        !construction::deduct_faction_resources(w.production, player, balance_rules().fuel.shipment_material_cost, Amount::zero())) {
        reason = "INSUFFICIENT MATERIALS";
        return false;
    }
    const Port& port = *w.transport.ports.port(port_id);
    const EntityId ship = transport::launch_cargo_ship(w.launch, player, port);
    if (ship == INVALID_ENTITY) {
        economy::update_storage(w.production, construction::faction_storage(w.production, player), balance_rules().fuel.shipment_material_cost, Amount::zero());
        reason = "UNIT CAP REACHED";
        return false;
    }
    const legacy::Single speed = transport::speed_at_least_one(
        legacy::Single::from_fixed(get_unit_prototypes().at(*transport::cargo_ship_type(player)).speed));
    const Fixed berth_x = transport::single_rounded(port.berth_x), berth_y = transport::single_rounded(port.berth_y);
    const Fixed lane = motion::length(berth_x - transport::single_rounded(port.entry_x),
                                      berth_y - transport::single_rounded(port.entry_y));
    const uint32_t total = transport::estimate_ticks(legacy::Single::from_fixed(lane), speed);
    FuelShipment shipment{player, berth_x, berth_y, total, ship, total};
    shipment.port_id = port_id;
    w.fuel.shipments.push_back(shipment);
    reason = "FUEL SHIPMENT INBOUND BY SEA";
    return true;
}

}  // namespace rts::economy
