#include "transport/delivery_orders.hpp"

#include <algorithm>

#include "data/balance_rules.hpp"
#include "environment/road_system.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/number_types.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::transport {

bool order_delivery(const TransportOrderWorld& w, FactionId faction, UnitType type) {
    if (!delivery_refusal(w.view, faction, type).empty()) return false;
    const auto& proto = get_unit_prototypes().at(type);
    const Amount cost = construction::unit_metal_cost(faction, type);
    if (!construction::deduct_faction_resources(w.production, faction, cost, Amount::zero())) return false;
    w.transport.inbound.push_back({faction, type, w.tick + airlift_ticks(proto.build_time_seconds)});
    return true;
}

bool order_delivery_via(const TransportOrderWorld& w, FactionId faction, UnitType type, GroundTransport mode) {
    if (mode == GroundTransport::AIR) return order_delivery(w, faction, type);
    if (mode == GroundTransport::SEA) return order_sea_delivery(w, faction, type, 0);
    if (!delivery_refusal_via(w.view, faction, type, mode).empty()) return false;
    const Amount cost = construction::unit_metal_cost(faction, type);
    if (!construction::deduct_faction_resources(w.production, faction, cost, Amount::zero())) return false;
    const auto route = transport_route(w.transport, faction, mode);
    const Fixed length = motion::length(route.terminal_x - route.entry_x, route.terminal_y - route.entry_y);
    const TransportRules& rules = balance_rules().transport;
    const std::int64_t speed = mode == GroundTransport::RAIL ? rules.rail_speed : rules.road_speed;   // metres a second
    int queued_on_route = 0;
    for (const auto& inbound : w.transport.inbound)
        if (inbound.faction == faction && inbound.route_mode == static_cast<uint8_t>(mode)) ++queued_on_route;
    const Schedule schedule = overland(
        get_unit_prototypes().at(type).build_time_seconds, queued_on_route, length, speed);
    InboundForce force{faction, type, w.tick + schedule.arrive};
    force.route_mode = static_cast<uint8_t>(mode);
    force.order_id = w.transport.next_order_id++;
    force.launch_tick = w.tick + schedule.launch;
    w.transport.inbound.push_back(force);
    return true;
}

bool order_sea_delivery(const TransportOrderWorld& w, FactionId faction, UnitType type, uint32_t port_id) {
    if (!sea_delivery_refusal(w.view, faction, type, port_id).empty()) return false;
    if (port_id == 0) port_id = choose_port(w.view, faction);
    const Port* port = w.view.ports.port(port_id);
    if (!port) return false;
    const Amount cost = construction::unit_metal_cost(faction, type);
    if (!construction::deduct_faction_resources(w.production, faction, cost, Amount::zero())) return false;
    const auto ship = cargo_ship_type(faction);
    const legacy::Single speed = ship
        ? speed_at_least_one(legacy::Single::from_fixed(get_unit_prototypes().at(*ship).speed))
        : single_whole(7);
    // The lane is measured between its ends as single precision holds them.
    const Fixed lane = motion::length(
        single_rounded(port->berth_x) - single_rounded(port->entry_x),
        single_rounded(port->berth_y) - single_rounded(port->entry_y));
    int queued_by_sea = 0;
    for (const auto& inbound : w.transport.inbound)
        if (inbound.faction == faction && inbound.route_mode == static_cast<uint8_t>(GroundTransport::SEA)) ++queued_by_sea;
    // Orders fill a ship at a time; each further ship leaves a little later.
    const Schedule schedule = by_sea(
        get_unit_prototypes().at(type).build_time_seconds, queued_by_sea / balance_rules().transport.ship_capacity, lane, speed);
    InboundForce force{faction, type, w.tick + schedule.arrive};
    force.route_mode = static_cast<uint8_t>(GroundTransport::SEA);
    force.port_id = port_id;
    force.order_id = w.transport.next_order_id++;
    force.launch_tick = w.tick + schedule.launch;
    w.transport.inbound.push_back(force);
    return true;
}

bool order_naval_unit(const TransportOrderWorld& w, FactionId faction, UnitType type) {
    if (!naval_order_refusal(w.view, faction, type).empty()) return false;
    // Built at the held port nearest the command post, contested or not.
    const uint32_t port_id = nearest_port_to_post(w.view, faction, w.view.ports.usable_by(static_cast<int>(faction)));
    if (port_id == 0) return false;
    const Amount cost = construction::unit_metal_cost(faction, type);
    if (!construction::deduct_faction_resources(w.production, faction, cost, Amount::zero())) return false;
    InboundForce force{faction, type,
        w.tick + ticks_for(get_unit_prototypes().at(type).build_time_seconds)};
    force.route_mode = static_cast<uint8_t>(GroundTransport::SEA);
    force.port_id = port_id;
    force.naval_build = true;
    force.order_id = w.transport.next_order_id++;
    force.launch_tick = force.arrive_tick;
    w.transport.inbound.push_back(force);
    return true;
}

bool order_paradrop(const TransportOrderWorld& w, FactionId faction, UnitType type, Fixed drop_x, Fixed drop_y, int count) {
    if (!paradrop_refusal(w.view, faction, type, drop_x, drop_y, count).empty()) return false;
    const Amount cost = construction::unit_metal_cost(faction, type) * count;
    if (!construction::deduct_faction_resources(w.production, faction, cost, Amount::zero())) return false;
    const Schedule schedule = paradrop_schedule(w.view.map.grids.ground, get_unit_prototypes().at(type), drop_x);
    InboundForce force{faction, type, w.tick + schedule.arrive};
    force.airdrop = true;
    force.count = count;
    force.launch_tick = w.tick + schedule.launch;
    force.drop_x = drop_x;
    force.drop_y = drop_y;
    force.drop_sequence = w.transport.paradrop_sequence++;
    w.transport.inbound.push_back(force);
    return true;
}

// Orders a unit the way a faction normally gets one: delivered when the transport rule is on for
// ground units, otherwise built by its line.
bool order_unit(const TransportOrderWorld& w, FactionId faction, UnitType type, Fixed x, Fixed y) {
    if (needs_delivery(w.transport, type)) return order_delivery(w, faction, type);
    const EntityId line = construction::faction_line(w.production, faction);
    return line != INVALID_ENTITY && construction::queue_unit(w.production, line, faction, type, x, y);
}

bool configure_transport_route(TransportState& transport, Pathfinding& ground, const construction::MapView& map,
                               FactionId faction, GroundTransport mode, Fixed entry_x, Fixed entry_y,
                               Fixed terminal_x, Fixed terminal_y) {
    const size_t side = static_cast<size_t>(faction);
    const int route = static_cast<int>(mode) - 1;
    if (side >= kSideCount || route < 0 || route >= 2) return false;
    const Fixed run_x = terminal_x - entry_x, run_y = terminal_y - entry_y;
    // 100 m to 20 km, measured as single precision measured it, and checked every 100 m or less.
    const auto length = legacy::Single::from_fixed(motion::length(run_x, run_y));
    if (length < single_whole(100) || length > single_whole(20000)) return false;
    const std::int64_t count = std::max<std::int64_t>(1, (length / single_whole(100)).ceil_int());
    for (std::int64_t sample = 0; sample <= count; ++sample) {
        if (!construction::is_land_position(map, entry_x + mow::sim::mul_div(run_x, sample, count),
                              entry_y + mow::sim::mul_div(run_y, sample, count))) return false;
    }
    transport.routes[side][static_cast<size_t>(route)] = {true, entry_x, entry_y, terminal_x, terminal_y};
    if (mode == GroundTransport::ROAD) {
        RoadSegment paved;
        paved.owner = faction;
        paved.start_x = entry_x;
        paved.start_y = entry_y;
        paved.end_x = terminal_x;
        paved.end_y = terminal_y;
        paved.width = balance_rules().transport.route_road_width;
        paved.completed = true;
        environment::apply_completed_road(ground, paved);
    }
    return true;
}

bool set_landing_zone(TransportState& transport, const construction::MapView& map, FactionId faction, Fixed x, Fixed y) {
    const auto index = static_cast<size_t>(faction);
    if (index >= kSideCount ||
        !map.grids.ground.is_walkable(map.grids.ground.to_grid_x(x), map.grids.ground.to_grid_y(y)) || !construction::is_land_position(map, x, y)) {
        return false;
    }
    transport.has_landing_zone[index] = true;
    transport.landing_zones[index] = {x, y};
    return true;
}

}  // namespace rts::transport
