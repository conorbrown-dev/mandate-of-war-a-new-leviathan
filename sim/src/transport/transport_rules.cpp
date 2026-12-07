#include "territory/installations.hpp"
#include "units/unit_groups.hpp"
#include "transport/transport_rules.hpp"

#include <algorithm>

#include "ecs/components/faction.hpp"
#include "ecs/components/weapon.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/number_types.hpp"
#include "spatial/spatial_grid.hpp"
#include "units/unit_roster.hpp"

namespace rts::transport {

// Under the transport rule ground units arrive by transport; aircraft and boats keep their own way.
bool needs_delivery(const TransportState& transport, UnitType type) {
    if (!transport.by_transport) return false;
    const auto proto = get_unit_prototypes().find(type);
    return proto != get_unit_prototypes().end() && !proto->second.is_aircraft && !proto->second.is_naval;
}

// Sorties and shipments in the air: what the in-air limit counts.
int inbound_count(const TransportState& transport, FactionId faction) {
    int count = 0;
    for (const auto& force : transport.inbound) count += force.faction == faction ? 1 : 0;
    return count;
}

// Units in the air: a stick of three counts three. What the unit cap counts.
int inbound_unit_count(const TransportState& transport, FactionId faction) {
    int count = 0;
    // Each order inbound by its weight on the cap: its group, each member by its figures.
    for (const auto& force : transport.inbound) count += force.faction == faction ? force.count * units::order_weight(force.type) : 0;
    return count;
}

// Where a faction's ground forces land, if anywhere.
bool landing_site(const TransportView& view, FactionId faction, Fixed& x, Fixed& y) {
    Fixed airfield_x, airfield_y;
    if (territory::active_installation_position(view.territory, faction, InstallationType::AIRFIELD, airfield_x, airfield_y)) {
        // Land just clear of the airfield's runway: beyond either end of its
        // 750 m site first, then beside it, taking the nearest ground that a
        // unit can actually stand on.
        for (const int distance : {460, 520, 600, 700, 850, 1000}) {
            for (const int direction : {1, -1}) {
                const Fixed site_y = airfield_y + Fixed::from_int(direction * distance);
                if (view.map.grids.ground.is_walkable(view.map.grids.ground.to_grid_x(airfield_x), view.map.grids.ground.to_grid_y(site_y)) &&
                    construction::is_land_position(view.map, airfield_x, site_y)) {
                    x = airfield_x;
                    y = site_y;
                    return true;
                }
            }
        }
        for (const int distance : {210, 300, 420}) {
            for (const int direction : {1, -1}) {
                const Fixed site_x = airfield_x + Fixed::from_int(direction * distance);
                if (view.map.grids.ground.is_walkable(view.map.grids.ground.to_grid_x(site_x), view.map.grids.ground.to_grid_y(airfield_y)) &&
                    construction::is_land_position(view.map, site_x, airfield_y)) {
                    x = site_x;
                    y = airfield_y;
                    return true;
                }
            }
        }
        // An airfield with no open ground around it cannot receive forces.
        return false;
    }
    const auto index = static_cast<size_t>(faction);
    if (index < kSideCount && view.transport.has_landing_zone[index]) {
        x = view.transport.landing_zones[index][0];
        y = view.transport.landing_zones[index][1];
        return true;
    }
    return false;
}

// Empty when the faction can order this unit now, else why not.
std::string delivery_refusal(const TransportView& view, FactionId faction, UnitType type) {
    const auto proto = get_unit_prototypes().find(type);
    if (proto == get_unit_prototypes().end() || proto->second.faction != faction) return "UNKNOWN UNIT";
    Fixed x, y;
    if (!landing_site(view, faction, x, y)) return "AIRFIELD REQUIRED FOR REINFORCEMENTS";
    if (inbound_count(view.transport, faction) >= balance_rules().transport.max_inbound_forces) return "TRANSPORT QUEUE FULL";
    if (!units::room_for_order(view.roster, faction, type, inbound_unit_count(view.transport, faction))) return "UNIT CAP REACHED";
    const EntityId line = construction::faction_line(view.production, faction);
    const auto line_it = view.production.production_lines.find(line);
    if (line_it == view.production.production_lines.end()) return "NO PRODUCTION LINE";
    const auto storage = view.production.storages.find(line_it->second.storage_id);
    const Amount cost = construction::unit_metal_cost(faction, type);
    if (storage == view.production.storages.end() || storage->second.tactical.materials.current < cost) {
        return "INSUFFICIENT MATERIALS";
    }
    return {};
}

TransportRoute transport_route(const TransportState& transport, FactionId faction, GroundTransport mode) {
    const size_t side = static_cast<size_t>(faction);
    const int route = static_cast<int>(mode) - 1;
    if (side >= kSideCount || route < 0 || route >= 2) return {};
    return transport.routes[side][static_cast<size_t>(route)];
}

std::string delivery_refusal_via(const TransportView& view, FactionId faction, UnitType type, GroundTransport mode) {
    if (mode == GroundTransport::AIR) return delivery_refusal(view, faction, type);
    if (mode == GroundTransport::SEA) return sea_delivery_refusal(view, faction, type, 0);
    const auto proto = get_unit_prototypes().find(type);
    if (!view.transport.by_transport || proto == get_unit_prototypes().end() || proto->second.faction != faction ||
        !needs_delivery(view.transport, type)) return "UNKNOWN GROUND FORCE";
    if (!transport_route(view.transport, faction, mode).enabled) return mode == GroundTransport::RAIL ? "RAIL ROUTE UNAVAILABLE" : "ROAD ROUTE UNAVAILABLE";
    if (inbound_count(view.transport, faction) >= balance_rules().transport.max_inbound_forces) return "TRANSPORT QUEUE FULL";
    if (!units::room_for_order(view.roster, faction, type, inbound_unit_count(view.transport, faction))) return "UNIT CAP REACHED";
    const EntityId line = construction::faction_line(view.production, faction);
    const auto line_it = view.production.production_lines.find(line);
    if (line_it == view.production.production_lines.end()) return "NO PRODUCTION LINE";
    const auto storage = view.production.storages.find(line_it->second.storage_id);
    const Amount cost = construction::unit_metal_cost(faction, type);
    if (storage == view.production.storages.end() || storage->second.tactical.materials.current < cost)
        return "INSUFFICIENT MATERIALS";
    return {};
}

// The side's unarmed cargo vessel.
std::optional<UnitType> cargo_ship_type(FactionId faction) {
    std::optional<UnitType> cargo;
    for (const auto& [type, prototype] : get_unit_prototypes()) {
        if (prototype.faction == faction && prototype.cargo_transport && prototype.is_naval && (!cargo || type < *cargo)) cargo = type;
    }
    return cargo;
}

// The side's unarmed cargo aircraft, which flies shipments and drops in.
std::optional<UnitType> cargo_aircraft_type(FactionId faction) {
    std::optional<UnitType> cargo;
    for (const auto& [type, prototype] : get_unit_prototypes()) {
        if (prototype.faction == faction && prototype.cargo_transport && prototype.is_aircraft && (!cargo || type < *cargo)) cargo = type;
    }
    return cargo;
}

bool sea_lane_contested(const TransportView& view, FactionId faction, uint32_t port_id) {
    const Port* port = view.ports.port(port_id);
    if (!port) return true;
    const Fixed lane_x = port->berth_x - port->entry_x;
    const Fixed lane_y = port->berth_y - port->entry_y;
    // The lane's squared length counts as at least a square metre, so on a lane shorter than a
    // metre the point measured to stops short of the nearest. No shipped lane is that short.
    const bool stub = motion::closer_than(lane_x, lane_y, Fixed::one());
    // Only what the side can see blocks it, so a lane never gives away a hidden ship.
    for (const EntityId enemy : fog::seen_enemies(view.sight, faction)) {
        const auto* position = view.sight.components.get_component<Position>(enemy);
        const auto* data = view.sight.components.get_component<UnitData>(enemy);
        const auto* weapon = view.sight.components.get_component<Weapon>(enemy);
        if (!position || !data || !weapon || weapon->damage <= Amount::zero()) continue;
        const auto prototype = get_unit_prototypes().find(static_cast<UnitType>(data->unit_type));
        if (prototype == get_unit_prototypes().end() || !prototype->second.is_naval) continue;
        const Fixed ship_x = position->x, ship_y = position->y;
        motion::PlanarPoint nearest = motion::nearest_on_segment(ship_x, ship_y, port->entry_x, port->entry_y,
                                                                 port->berth_x, port->berth_y);
        if (stub) {
            const Fixed along = mow::sim::clamp((ship_x - port->entry_x) * lane_x + (ship_y - port->entry_y) * lane_y,
                                                Fixed::zero(), Fixed::one());
            nearest = {port->entry_x + lane_x * along, port->entry_y + lane_y * along};
        }
        if (motion::within(ship_x - nearest.x, ship_y - nearest.y, balance_rules().transport.sea_lane_clearance)) return true;
    }
    return false;
}

// The facility of the nearest enemy port within the radius that the side can see and that stands.
EntityId port_attack_target(const TransportView& view, FactionId faction, Fixed x, Fixed y, Fixed radius) {
    EntityId best = INVALID_ENTITY;
    Fixed best_dx, best_dy;
    for (const auto& [id, port] : view.ports.ports()) {
        if (port.owner < 0 || port.owner == static_cast<int>(faction) || port.destroyed || port.entity == INVALID_ENTITY) continue;
        if (!fog::is_visible_to(view.sight, faction, port.entity)) continue;
        const Fixed dx = port.x - x, dy = port.y - y;
        if (!motion::within(dx, dy, radius)) continue;
        if (best != INVALID_ENTITY && motion::squared_less(best_dx, best_dy, dx, dy)) continue;   // further than the best
        best_dx = dx;
        best_dy = dy;
        best = port.entity;
    }
    return best;
}

// The port of these nearest the side's command post's store, the first listed of any as near;
// the first listed if the side has no store. 0 for none.
uint32_t nearest_port_to_post(const TransportView& view, FactionId faction, const std::vector<uint32_t>& ids) {
    const auto storage = view.production.storages.find(construction::faction_line(view.production, faction));
    uint32_t best = 0;
    Fixed best_dx, best_dy;
    for (const uint32_t id : ids) {
        const Port& port = *view.ports.port(id);
        Fixed dx, dy;
        if (storage != view.production.storages.end()) {
            dx = port.x - storage->second.x;
            dy = port.y - storage->second.y;
        }
        if (best != 0 && !motion::squared_less(dx, dy, best_dx, best_dy)) continue;
        best_dx = dx;
        best_dy = dy;
        best = id;
    }
    return best;
}

// The held port with a clear lane nearest the side's command post, or 0.
uint32_t choose_port(const TransportView& view, FactionId faction) {
    std::vector<uint32_t> open = view.ports.usable_by(static_cast<int>(faction));
    std::erase_if(open, [&view, faction](uint32_t id) { return sea_lane_contested(view, faction, id); });
    return nearest_port_to_post(view, faction, open);
}

// Empty when the side can ship this unit in now (port 0 picks the best port).
std::string sea_delivery_refusal(const TransportView& view, FactionId faction, UnitType type, uint32_t port_id) {
    const auto proto = get_unit_prototypes().find(type);
    if (!view.transport.by_transport || proto == get_unit_prototypes().end() || proto->second.faction != faction ||
        !needs_delivery(view.transport, type)) return "UNKNOWN GROUND FORCE";
    if (!cargo_ship_type(faction)) return "NO CARGO SHIP";
    if (view.ports.owned_by(static_cast<int>(faction)).empty()) return "NO PORT HELD";
    if (view.ports.usable_by(static_cast<int>(faction)).empty()) return "PORT DESTROYED";
    if (port_id != 0) {
        const Port* port = view.ports.port(port_id);
        if (!port || port->owner != static_cast<int>(faction)) return "PORT NOT HELD";
        if (port->destroyed) return "PORT DESTROYED";
        if (sea_lane_contested(view, faction, port_id)) return "SEA LANE CONTESTED";
    } else if (choose_port(view, faction) == 0) {
        return "SEA LANE CONTESTED";
    }
    if (inbound_count(view.transport, faction) >= balance_rules().transport.max_inbound_forces) return "TRANSPORT QUEUE FULL";
    if (!units::room_for_order(view.roster, faction, type, inbound_unit_count(view.transport, faction))) return "UNIT CAP REACHED";
    const EntityId line = construction::faction_line(view.production, faction);
    const auto line_it = view.production.production_lines.find(line);
    if (line_it == view.production.production_lines.end()) return "NO PRODUCTION LINE";
    const auto storage = view.production.storages.find(line_it->second.storage_id);
    const Amount cost = construction::unit_metal_cost(faction, type);
    if (storage == view.production.storages.end() || storage->second.tactical.materials.current < cost)
        return "INSUFFICIENT MATERIALS";
    return {};
}

bool is_warship(UnitType type) {
    const auto proto = get_unit_prototypes().find(type);
    return proto != get_unit_prototypes().end() && proto->second.is_naval && !proto->second.cargo_transport;
}

std::string naval_order_refusal(const TransportView& view, FactionId faction, UnitType type) {
    const auto proto = get_unit_prototypes().find(type);
    if (!view.transport.by_transport || proto == get_unit_prototypes().end() || proto->second.faction != faction || !is_warship(type))
        return "UNKNOWN WARSHIP";
    if (view.ports.owned_by(static_cast<int>(faction)).empty()) return "NO PORT HELD";
    if (view.ports.usable_by(static_cast<int>(faction)).empty()) return "PORT DESTROYED";
    if (inbound_count(view.transport, faction) >= balance_rules().transport.max_inbound_forces) return "TRANSPORT QUEUE FULL";
    if (!units::room_for_order(view.roster, faction, type, inbound_unit_count(view.transport, faction))) return "UNIT CAP REACHED";
    const EntityId line = construction::faction_line(view.production, faction);
    const auto line_it = view.production.production_lines.find(line);
    if (line_it == view.production.production_lines.end()) return "NO PRODUCTION LINE";
    const auto storage = view.production.storages.find(line_it->second.storage_id);
    const Amount cost = construction::unit_metal_cost(faction, type);
    if (storage == view.production.storages.end() || storage->second.tactical.materials.current < cost)
        return "INSUFFICIENT MATERIALS";
    return {};
}

std::string paradrop_refusal(const TransportView& view, FactionId faction, UnitType type, Fixed x, Fixed y, int count) {
    const auto proto = get_unit_prototypes().find(type);
    if (proto == get_unit_prototypes().end() || proto->second.faction != faction) return "UNKNOWN UNIT";
    if (!view.transport.by_transport || !needs_delivery(view.transport, type) || !proto->second.airdrop) return "CANNOT BE AIRDROPPED";
    if (count < 1 || count > balance_rules().transport.max_paradrop_stick) return "BAD STICK SIZE";
    if (!cargo_aircraft_type(faction)) return "NO CARGO AIRCRAFT";
    if (!construction::is_land_position(view.map, x, y) ||
        !view.map.grids.ground.is_walkable(view.map.grids.ground.to_grid_x(x), view.map.grids.ground.to_grid_y(y))) return "NO DROP ZONE THERE";
    // Nobody jumps blind: the drop zone must be watched when the drop is ordered.
    if (!view.sight.sight.vision.visible(faction, x, y)) return "DROP ZONE NOT SCOUTED";
    if (inbound_count(view.transport, faction) >= balance_rules().transport.max_inbound_forces) return "TRANSPORT QUEUE FULL";
    if (units::unit_count(view.roster, faction) + inbound_unit_count(view.transport, faction) + count * units::order_weight(type) >
        units::unit_cap(view.roster)) return "UNIT CAP REACHED";
    const EntityId line = construction::faction_line(view.production, faction);
    const auto line_it = view.production.production_lines.find(line);
    if (line_it == view.production.production_lines.end()) return "NO PRODUCTION LINE";
    const auto storage = view.production.storages.find(line_it->second.storage_id);
    const Amount cost = construction::unit_metal_cost(faction, type) * count;
    if (storage == view.production.storages.end() || storage->second.tactical.materials.current < cost) {
        return "INSUFFICIENT MATERIALS";
    }
    return {};
}

// Where transports come in from: one cell west of the westmost cell's centre, in single precision.
legacy::Single transport_entry_x(const Pathfinding& ground) {
    return legacy::Single::from_fixed(ground.west_centre()) - legacy::Single::from_fixed(ground.cell_extent());
}

// The paradrop's schedule from the order, in ticks (transport_timing.hpp).
Schedule paradrop_schedule(const Pathfinding& ground, const UnitPrototype& prototype, Fixed drop_x) {
    const auto cargo = cargo_aircraft_type(prototype.faction);
    const legacy::Single speed = cargo ? legacy::Single::from_fixed(get_unit_prototypes().at(*cargo).speed)
                                       : single_whole(90);
    return paradrop(prototype.build_time_seconds, drop_x,
                               transport_entry_x(ground), balance_rules().transport.paradrop_release_radius, speed);
}

uint32_t paradrop_ticks(const Pathfinding& ground, UnitType type, Fixed x) {
    const auto proto = get_unit_prototypes().find(type);
    if (proto == get_unit_prototypes().end()) return 0;
    return paradrop_schedule(ground, proto->second, x).arrive;
}

}  // namespace rts::transport
