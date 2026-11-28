#pragma once
// Economy: ordering fuel in. Fuel is never produced on the map: it is shipped in or captured.
#include <string>

#include "production/production_manager.hpp"
#include "simulation/fuel_supply.hpp"
#include "simulation/world_state.hpp"
#include "transport/carrier_launch.hpp"
#include "transport/transport_rules.hpp"

namespace rts::economy {

struct FuelOrderView {
    const FuelState& fuel;
    transport::TransportView transport;
};

// What a fuel order writes: the payment, the carrier and the shipment under way.
struct FuelOrderWorld {
    struct {
        FuelState& fuel;
        transport::TransportView transport;
    } view;
    ProductionManager& production;
    transport::LaunchWorld launch;
};

const FuelShipment* fuel_shipment(const FuelState& fuel, FactionId faction);
std::string fuel_shipment_refusal(const FuelOrderView& view, FactionId player, bool by_sea);
bool request_fuel_shipment(const FuelOrderWorld& w, FactionId player);
bool request_sea_fuel_shipment(const FuelOrderWorld& w, FactionId player);

}  // namespace rts::economy
