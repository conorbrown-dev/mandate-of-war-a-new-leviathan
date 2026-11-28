#pragma once
// Transport: what may be ordered to arrive, how and when. Questions only: nothing here writes.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "data/balance_rules.hpp"
#include "ecs/component_manager.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/territorial_control.hpp"
#include "fog_of_war/sight.hpp"
#include "production/construction_sites.hpp"
#include "production/production_manager.hpp"
#include "simulation/ports.hpp"
#include "simulation/transport_timing.hpp"
#include "simulation/world_state.hpp"

namespace rts::transport {

// What judging a delivery reads.
struct TransportView {
    const TransportState& transport;
    const ProductionManager& production;
    const UnitRoster& roster;
    construction::MapView map;
    const TerritorialControlManager& territory;
    const PortNetwork& ports;
    fog::SightView sight;
};

bool needs_delivery(const TransportState& transport, UnitType type);
int inbound_count(const TransportState& transport, FactionId faction);
int inbound_unit_count(const TransportState& transport, FactionId faction);
bool landing_site(const TransportView& view, FactionId faction, Fixed& x, Fixed& y);
std::string delivery_refusal(const TransportView& view, FactionId faction, UnitType type);
TransportRoute transport_route(const TransportState& transport, FactionId faction, GroundTransport mode);
std::string delivery_refusal_via(const TransportView& view, FactionId faction, UnitType type, GroundTransport mode);
std::optional<UnitType> cargo_ship_type(FactionId faction);
std::optional<UnitType> cargo_aircraft_type(FactionId faction);
bool sea_lane_contested(const TransportView& view, FactionId faction, uint32_t port_id);
EntityId port_attack_target(const TransportView& view, FactionId faction, Fixed x, Fixed y, Fixed radius);
uint32_t nearest_port_to_post(const TransportView& view, FactionId faction, const std::vector<uint32_t>& ids);
uint32_t choose_port(const TransportView& view, FactionId faction);
std::string sea_delivery_refusal(const TransportView& view, FactionId faction, UnitType type, uint32_t port_id);
bool is_warship(UnitType type);
std::string naval_order_refusal(const TransportView& view, FactionId faction, UnitType type);
std::string paradrop_refusal(const TransportView& view, FactionId faction, UnitType type, Fixed x, Fixed y, int count);
legacy::Single transport_entry_x(const Pathfinding& ground);
Schedule paradrop_schedule(const Pathfinding& ground, const UnitPrototype& prototype, Fixed drop_x);
uint32_t paradrop_ticks(const Pathfinding& ground, UnitType type, Fixed x);

}  // namespace rts::transport
