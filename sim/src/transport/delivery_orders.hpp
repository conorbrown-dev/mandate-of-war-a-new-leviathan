#pragma once
// Transport: ordering forces to arrive. An order pays now and joins the inbound list.
#include "production/production_manager.hpp"
#include "transport/transport_rules.hpp"

namespace rts::transport {

struct TransportOrderWorld {
    TransportState& transport;
    ProductionManager& production;
    TransportView view;
    uint32_t tick;
};

bool order_delivery(const TransportOrderWorld& w, FactionId faction, UnitType type);
bool order_delivery_via(const TransportOrderWorld& w, FactionId faction, UnitType type, GroundTransport mode);
bool order_sea_delivery(const TransportOrderWorld& w, FactionId faction, UnitType type, uint32_t port_id);
bool order_naval_unit(const TransportOrderWorld& w, FactionId faction, UnitType type);
bool order_paradrop(const TransportOrderWorld& w, FactionId faction, UnitType type, Fixed drop_x, Fixed drop_y, int count);
// Orders a unit the way a faction normally gets one: delivered when the transport rule is on for
// ground units, otherwise built by its line.
bool order_unit(const TransportOrderWorld& w, FactionId faction, UnitType type, Fixed x, Fixed y);
// Scenario set-up of a side's road or rail corridor; a road corridor is also paved.
bool configure_transport_route(TransportState& transport, Pathfinding& ground, const construction::MapView& map,
                               FactionId faction, GroundTransport mode, Fixed entry_x, Fixed entry_y,
                               Fixed terminal_x, Fixed terminal_y);
bool set_landing_zone(TransportState& transport, const construction::MapView& map, FactionId faction, Fixed x, Fixed y);

}  // namespace rts::transport
