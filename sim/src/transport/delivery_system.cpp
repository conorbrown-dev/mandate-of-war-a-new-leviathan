#include "transport/delivery_system.hpp"

#include <algorithm>
#include <array>

#include "data/balance_rules.hpp"
#include "ecs/components/faction.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/number_types.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::transport {

namespace {
// The cargo comes ashore on open ground beside the quay, on its own spot.
bool unload_at_port(const DeliverySystemWorld& w, const InboundForce& force, const Port& port) {
    for (int attempt = 0; attempt < 24; ++attempt) {
        const motion::Angle bearing = motion::golden_spiral(force.order_id + static_cast<uint32_t>(attempt) * 5u);
        const Fixed reach = Fixed::from_int(25 + 8 * attempt);
        const Fixed x = port.x + mow::sim::cos(bearing) * reach;
        const Fixed y = port.y + mow::sim::sin(bearing) * reach;
        if (!construction::is_land_position(w.view.map, x, y)) continue;
        if (units::create_unit_with_type(w.launch.spawn, x, y, force.type, force.faction) >= 0) return true;
    }
    return false;
}

// Parachutes drift, so each unit comes down on its own spot around the drop
// point: a sunflower spiral by order, with the radius varied by a fixed hash so
// the drop is scattered but the same in every playback. A spot a unit cannot
// stand on is passed over for the next one out, then the point itself.
bool land_paradrop(const DeliverySystemWorld& w, const InboundForce& force) {
    // Each unit of a stick has its own place in the sequence; the first of a
    // drop keeps the drop's own number, so single drops land where they did.
    const uint32_t sequence = force.drop_sequence + static_cast<uint32_t>(force.dropped) * 5u;
    uint32_t hash = sequence * 2654435761u;
    hash ^= hash >> 15;
    for (int attempt = 0; attempt < 12; ++attempt) {
        const motion::Angle bearing = motion::golden_spiral(sequence + static_cast<uint32_t>(attempt) * 7u);
        // 0.35 to 1 of the scatter, in millionths by the hash; from 0.4 of that, a tenth more each
        // try, up to all of it.
        const std::int64_t spread = 350000 + 650 * std::int64_t{(hash >> 8) % 1000u};
        const std::int64_t tenths = std::min(10, 4 + attempt);
        const Fixed reach = mow::sim::mul_div(balance_rules().transport.paradrop_scatter, spread * tenths, 10000000);
        const Fixed x = force.drop_x + mow::sim::cos(bearing) * reach;
        const Fixed y = force.drop_y + mow::sim::sin(bearing) * reach;
        if (!construction::is_land_position(w.view.map, x, y) ||
            !w.view.map.grids.ground.is_walkable(w.view.map.grids.ground.to_grid_x(x), w.view.map.grids.ground.to_grid_y(y))) continue;
        if (units::create_unit_with_type(w.launch.spawn, x, y, force.type, force.faction) >= 0) return true;
    }
    return units::create_unit_with_type(w.launch.spawn, force.drop_x, force.drop_y, force.type, force.faction) >= 0;
}
}  // namespace

void delivery_system(const DeliverySystemWorld& w) {
    if (w.transport.inbound.empty()) return;
    std::array<int, kSideCount> landed{};
    for (size_t index = 0; index < w.transport.inbound.size();) {
        const auto force = w.transport.inbound[index];
        Fixed site_x, site_y;
        if (force.airdrop && !force.released) {
            auto& flight = w.transport.inbound[index];
            if (flight.transport == INVALID_ENTITY) {
                // Ready: the aircraft takes off from beyond the west map edge.
                if (w.tick >= flight.launch_tick)
                    flight.transport = launch_cargo_aircraft(w.launch, flight.faction, flight.drop_x, flight.drop_y);
                ++index;
                continue;
            }
            const auto* position = w.removal.components.get_component<Position>(flight.transport);
            if (!position || units::is_dead(w.removal.components, flight.transport)) {
                ++w.transport.paradrops_lost[static_cast<size_t>(flight.faction)];
                w.transport.inbound.erase(w.transport.inbound.begin() + static_cast<std::ptrdiff_t>(index));
                continue;
            }
            const auto distance = legacy::Single::from_fixed(motion::length(
                flight.drop_x - position->x, flight.drop_y - position->y));
            const auto* data = w.removal.components.get_component<UnitData>(flight.transport);
            const legacy::Single speed = speed_at_least_one(
                data ? legacy::Single::from_fixed(data->speed)
                     : single_whole(balance_rules().transport.fallback_cargo_aircraft_speed));
            if (distance <= legacy::Single::from_fixed(balance_rules().transport.paradrop_release_radius)) {
                // Released over the zone: the unit comes down under canopy and
                // the aircraft, unloaded, leaves the theatre.
                flight.released = true;
                flight.arrive_tick = w.tick + parachute_ticks();
                units::destroy_unit(w.removal, flight.transport);
                flight.transport = INVALID_ENTITY;
            } else {
                flight.arrive_tick = w.tick + drop_flight_ticks(distance, balance_rules().transport.paradrop_release_radius, speed);
            }
            ++index;
            continue;
        }
        if (force.airdrop) {
            if (force.arrive_tick > w.tick) {
                ++index;
                continue;
            }
            // The stick jumps together. A unit the cap or the ground refuses
            // stays in the air with the rest until there is room.
            auto& drop = w.transport.inbound[index];
            while (drop.count > 0 && units::unit_count(w.view.roster, drop.faction) < units::unit_cap(w.view.roster) && land_paradrop(w, drop)) {
                ++drop.dropped;
                --drop.count;
            }
            if (drop.count <= 0) {
                w.transport.inbound.erase(w.transport.inbound.begin() + static_cast<std::ptrdiff_t>(index));
            } else {
                ++index;
            }
            continue;
        }
        if (force.naval_build) {
            // A warship is launched at its port's berth once it is built, on the
            // first free spot of water; it waits there if its port is lost.
            const Port* port = w.view.ports.port(force.port_id);
            if (force.arrive_tick > w.tick || !port || port->owner != static_cast<int>(force.faction) || port->destroyed ||
                units::unit_count(w.view.roster, force.faction) >= units::unit_cap(w.view.roster)) {
                ++index;
                continue;
            }
            bool launched = false;
            for (int attempt = 0; attempt < 16 && !launched; ++attempt) {
                const motion::Angle bearing = motion::golden_spiral(force.order_id + static_cast<uint32_t>(attempt) * 3u);
                const Fixed reach = Fixed::from_int(attempt == 0 ? 0 : 30 + 12 * attempt);
                launched = units::create_unit_with_type(w.launch.spawn, port->berth_x + mow::sim::cos(bearing) * reach,
                    port->berth_y + mow::sim::sin(bearing) * reach, force.type, force.faction) >= 0;
            }
            if (launched) w.transport.inbound.erase(w.transport.inbound.begin() + static_cast<std::ptrdiff_t>(index));
            else ++index;
            continue;
        }
        if (force.route_mode == static_cast<uint8_t>(GroundTransport::SEA)) {
            auto& voyage = w.transport.inbound[index];
            const Port* port = w.view.ports.port(voyage.port_id);
            const auto same_voyage = [&](const InboundForce& other) {
                return other.route_mode == static_cast<uint8_t>(GroundTransport::SEA) && !other.naval_build &&
                    other.faction == voyage.faction && other.port_id == voyage.port_id;
            };
            if (voyage.transport == INVALID_ENTITY) {
                // Ready: the cargo ship sails in from the start of the sea lane,
                // taking along other orders for this port that are about to leave.
                if (w.tick >= voyage.launch_tick && port) {
                    const EntityId ship = launch_cargo_ship(w.launch, voyage.faction, *port);
                    if (ship != INVALID_ENTITY) {
                        voyage.transport = ship;
                        int carried = 1;
                        const uint32_t window = w.tick + balance_rules().transport.convoy_window_ticks;
                        for (size_t other = 0; other < w.transport.inbound.size() && carried < balance_rules().transport.ship_capacity; ++other) {
                            auto& candidate = w.transport.inbound[other];
                            if (other == index || !same_voyage(candidate) || candidate.transport != INVALID_ENTITY ||
                                candidate.launch_tick > window) continue;
                            candidate.transport = ship;
                            ++carried;
                        }
                    }
                }
                ++index;
                continue;
            }
            const EntityId ship = voyage.transport;
            const auto* position = w.removal.components.get_component<Position>(ship);
            if (!position || units::is_dead(w.removal.components, ship)) {
                // The ship is lost with everything aboard; it counts as one loss.
                ++w.transport.ships_lost[static_cast<size_t>(voyage.faction)];
                std::erase_if(w.transport.inbound, [ship](const InboundForce& other) { return other.transport == ship; });
                index = 0;
                continue;
            }
            if (!port) {
                ++index;
                continue;
            }
            const auto distance = legacy::Single::from_fixed(motion::length(
                single_rounded(port->berth_x) - position->x,
                single_rounded(port->berth_y) - position->y));
            const auto* data = w.removal.components.get_component<UnitData>(ship);
            const legacy::Single speed = speed_at_least_one(
                data ? legacy::Single::from_fixed(data->speed)
                     : single_whole(balance_rules().transport.fallback_cargo_ship_speed));
            const auto berth_reach = legacy::Single::from_fixed(balance_rules().ports.berth_radius);
            voyage.arrive_tick = w.tick + sailing_ticks(distance, berth_reach, speed);
            // A ship waits at the berth until its side holds the port and there is room.
            if (distance <= berth_reach && port->owner == static_cast<int>(voyage.faction) && !port->destroyed) {
                bool all_ashore = true;
                const size_t aboard_before = w.transport.inbound.size();
                for (size_t aboard = 0; aboard < w.transport.inbound.size();) {
                    if (w.transport.inbound[aboard].transport != ship) {
                        ++aboard;
                        continue;
                    }
                    const InboundForce cargo = w.transport.inbound[aboard];
                    if (units::unit_count(w.view.roster, cargo.faction) < units::unit_cap(w.view.roster) && unload_at_port(w, cargo, *port)) {
                        w.transport.inbound.erase(w.transport.inbound.begin() + static_cast<std::ptrdiff_t>(aboard));
                    } else {
                        all_ashore = false;
                        ++aboard;
                    }
                }
                if (all_ashore) units::destroy_unit(w.removal, ship);
                // The list changed if anything came ashore: start the pass again.
                // Otherwise the ship is waiting for room, and the pass moves on.
                if (w.transport.inbound.size() != aboard_before) index = 0;
                else ++index;
                continue;
            }
            ++index;
            continue;
        }
        // A force waits for an intact terminal if its route becomes unavailable.
        bool terminal_ready = false;
        if (force.route_mode == static_cast<uint8_t>(GroundTransport::AIR)) {
            terminal_ready = landing_site(w.view, force.faction, site_x, site_y);
        } else if (force.route_mode <= static_cast<uint8_t>(GroundTransport::RAIL)) {
            const auto route = transport_route(w.transport, force.faction, static_cast<GroundTransport>(force.route_mode));
            terminal_ready = route.enabled && construction::is_land_position(w.view.map, route.terminal_x, route.terminal_y);
            site_x = route.terminal_x;
            site_y = route.terminal_y;
        }
        if (force.arrive_tick > w.tick || !terminal_ready ||
            units::unit_count(w.view.roster, force.faction) >= units::unit_cap(w.view.roster)) {
            ++index;
            continue;
        }
        const int slot = landed[static_cast<size_t>(force.faction)]++;
        // Land in a loose block, spread so arrivals on one tick do not overlap.
        const Fixed spread_x = Fixed::from_int((slot % 6) * 14 - 35);   // columns centred on the site
        const Fixed spread_y = Fixed::from_int((slot / 6) * 14);
        // A force is only taken off the list once it is on the ground: if its
        // spot is refused, it tries the site itself, then circles and retries.
        const Fixed attempts[][2] = {{spread_x, spread_y}, {Fixed::zero(), Fixed::zero()}, {spread_x, -spread_y},
                                     {Fixed::from_int(-30), Fixed::from_int(30)}};
        bool landed_ok = false;
        for (const auto& offset : attempts) {
            if (units::create_unit_with_type(w.launch.spawn, site_x + offset[0], site_y + offset[1], force.type, force.faction) >= 0) {
                landed_ok = true;
                break;
            }
        }
        if (landed_ok) {
            w.transport.inbound.erase(w.transport.inbound.begin() + static_cast<std::ptrdiff_t>(index));
        } else {
            --landed[static_cast<size_t>(force.faction)];
            ++index;
        }
    }
}

}  // namespace rts::transport
