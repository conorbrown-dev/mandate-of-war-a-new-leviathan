#pragma once
// Economy: system "fuel_shipments". A shipment is delivered when its carrier gets there, and lost
// with it if the carrier is destroyed.
#include "ecs/components/territorial_control.hpp"
#include "production/production_manager.hpp"
#include "simulation/ports.hpp"
#include "simulation/world_state.hpp"
#include "units/unit_removal.hpp"

namespace rts::economy {

struct FuelShipmentWorld {
    FuelState& fuel;
    TransportState& transport;   // ships lost are counted with the transport losses
    const PortNetwork& ports;
    const TerritorialControlManager& territory;
    ProductionManager& production;
    units::UnitRemovalWorld removal;
};

void fuel_shipment_system(const FuelShipmentWorld& w);

}  // namespace rts::economy
