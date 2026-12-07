// Command application: the tick's orders are judged again and handed to the rule that carries each
// out. The only way a running match is changed.
#include "simulation/simulation.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <tuple>
#include <vector>
#include "production/engineer_orders.hpp"
#include "logistics/flight_orders.hpp"
#include "ecs/components/faction.hpp"
#include "simulation/number_types.hpp"
#include "spatial/spatial_grid.hpp"
#include "simulation/movement_tuning.hpp"
#include "units/unit_groups.hpp"
#include "ecs/components/unit_group.hpp"

namespace rts {

namespace {
// The orders a group takes together. Building, harvesting and returning are orders for units that are
// never grouped.
bool group_order(uint8_t type) {
    return type == static_cast<uint8_t>(CommandType::MOVE) || type == static_cast<uint8_t>(CommandType::ATTACK) ||
        type == static_cast<uint8_t>(CommandType::STOP) || type == static_cast<uint8_t>(CommandType::DEFEND) ||
        type == static_cast<uint8_t>(CommandType::PATROL);
}
}  // namespace

// An order to one member of a group is an order to every living member, in ascending id, in its
// place in the list. The same order to the same group again this tick (one for each member, as a
// selection of the whole group sends) is given once. A plain move to a group of more than one is
// given as a formation move at the narrowest spacing, so the group does not end on one point.
std::vector<InputCommand> Simulation::expand_group_orders(const std::vector<InputCommand>& commands) const {
    std::vector<InputCommand> expanded;
    expanded.reserve(commands.size());
    std::map<EntityId, std::vector<EntityId>> members;   // living members by group, ascending
    bool indexed = false;
    std::set<std::tuple<EntityId, uint8_t, uint8_t, int16_t, int16_t, uint32_t>> given;
    for (const auto& cmd : commands) {
        const EntityId group = group_order(cmd.cmd_type) ? units::group_of(world_.components, cmd.entity_id) : INVALID_ENTITY;
        if (group == INVALID_ENTITY) {
            expanded.push_back(cmd);
            continue;
        }
        if (!indexed) {
            for (const EntityId unit : world_.components.view<UnitGroup>()) {   // ascending id
                if (!units::is_dead(world_.components, unit))
                    members[world_.components.get_component<UnitGroup>(unit)->id].push_back(unit);
            }
            indexed = true;
        }
        const auto found = members.find(group);
        if (found == members.end()) {   // none left standing: judged as it is
            expanded.push_back(cmd);
            continue;
        }
        InputCommand order = cmd;
        int16_t spacing = 0;
        if (order.cmd_type == static_cast<uint8_t>(CommandType::MOVE) && order.extra == 0 && found->second.size() > 1 &&
            encode_command_steps(movement::tuning().minimum_formation_spacing, spacing) && spacing > 0) {
            order.extra = static_cast<uint32_t>(spacing);
        }
        if (!given.emplace(group, order.player_id, order.cmd_type, order.target_x, order.target_y, order.extra).second) continue;
        for (const EntityId member : found->second) {
            order.entity_id = member;
            expanded.push_back(order);
        }
    }
    return expanded;
}

void Simulation::process_commands() {
    const auto local_commands = expand_group_orders(world_.commands.get_local_commands());
    world_.commands.clear_local_commands();
    for (size_t i = 0; i < local_commands.size();) {
        const auto& cmd = local_commands[i++];
        if (!check_applied_command(cmd)) continue;
        if (!retasks_recon_flight(cmd)) release_recon_flight(cmd.entity_id);
        construction::drop_builds_on_new_order(world_.components, cmd);
        world_.command_log.push_back(cmd);
        world_.match_record.add_command(cmd);
        if (retask_recon_flight(cmd)) continue;
        if (cmd.cmd_type == static_cast<uint8_t>(CommandType::MOVE) && cmd.extra > 0) {
            std::vector<EntityId> formation{cmd.entity_id};
            while (i < local_commands.size()) {
                const auto& next = local_commands[i];
                if (next.cmd_type != cmd.cmd_type || next.player_id != cmd.player_id ||
                    next.target_x != cmd.target_x || next.target_y != cmd.target_y || next.extra != cmd.extra) break;
                ++i;
                if (check_applied_command(next) && std::find(formation.begin(), formation.end(), next.entity_id) == formation.end()) {
                    if (!retasks_recon_flight(next)) release_recon_flight(next.entity_id);
                    construction::drop_builds_on_new_order(world_.components, next);
                    world_.command_log.push_back(next);
                    world_.match_record.add_command(next);
                    // A recon plane in the group flies to the point itself, not in formation.
                    if (!retask_recon_flight(next)) formation.push_back(next.entity_id);
                }
            }
            move_units_formation(formation, command_metres(cmd.target_x), command_metres(cmd.target_y),
                                 command_metres(cmd.extra & ~MOVE_QUEUE_FLAG),
                                 (cmd.extra & MOVE_QUEUE_FLAG) != 0);
        } else {
            process_command_internal(cmd);
        }
    }
}

// A move order to a recon plane re-plots its flight: it flies straight to the
// new point and spends the rest of its time on station there. Returns whether
// the command was such an order (check_applied_command has already accepted it).
bool Simulation::retasks_recon_flight(const InputCommand& cmd) const {
    if (cmd.cmd_type != static_cast<uint8_t>(CommandType::MOVE) || (cmd.extra & MOVE_QUEUE_FLAG) != 0) return false;
    const auto* flight = world_.components.get_component<ReconFlight>(static_cast<EntityId>(cmd.entity_id));
    return flight && !flight->leaving;
}

bool Simulation::retask_recon_flight(const InputCommand& cmd) {
    if (!retasks_recon_flight(cmd)) return false;
    air::retask_recon_flight(movement_world(), static_cast<EntityId>(cmd.entity_id),
                             command_metres(cmd.target_x), command_metres(cmd.target_y));
    return true;
}

void Simulation::process_command_internal(const InputCommand& cmd) {
    if (!check_applied_command(cmd)) return;
    if (retask_recon_flight(cmd)) return;
    switch (cmd.cmd_type) {
        case static_cast<uint8_t>(CommandType::MOVE): {
            air::launch_if_parked(movement_world(), cmd.entity_id);
            const Fixed target_x = command_metres(cmd.target_x);
            const Fixed target_y = command_metres(cmd.target_y);

            if ((cmd.extra & MOVE_QUEUE_FLAG) != 0) {
                queue_unit_move_with_route(static_cast<EntityId>(cmd.entity_id), target_x, target_y, target_x, target_y);
            } else if (cmd.extra != 0) {
                // The route point is the target moved over by the spacing.
                const Fixed spacing = command_metres(cmd.extra);
                const Fixed route_x = target_x + spacing;
                const Fixed route_y = target_y + spacing;
                move_unit_with_route(static_cast<EntityId>(cmd.entity_id), target_x, target_y, route_x, route_y);
            } else {
                move_unit(static_cast<EntityId>(cmd.entity_id), target_x, target_y);
            }
            break;
        }
        case static_cast<uint8_t>(CommandType::ATTACK): {
            attack_unit(static_cast<EntityId>(cmd.entity_id), static_cast<EntityId>(cmd.extra));
            break;
        }
        case static_cast<uint8_t>(CommandType::STOP): {
            stop_unit(cmd.entity_id);
            break;
        }
        case static_cast<uint8_t>(CommandType::BUILD): {
            const Fixed build_x = command_metres(cmd.target_x);
            const Fixed build_y = command_metres(cmd.target_y);
            if (cmd.extra == FUEL_SHIPMENT_ORDER_FLAG) {
                if (const auto* owner = world_.components.get_component<Faction>(cmd.entity_id)) request_fuel_shipment(owner->faction_id);
                break;
            }
            if (cmd.extra == (FUEL_SHIPMENT_ORDER_FLAG | SEA_DELIVERY_ORDER_FLAG)) {
                if (const auto* owner = world_.components.get_component<Faction>(cmd.entity_id)) request_sea_fuel_shipment(owner->faction_id);
                break;
            }
            if ((cmd.extra & PARADROP_ORDER_FLAG) != 0) {
                const auto* owner = world_.components.get_component<Faction>(cmd.entity_id);
                const int stick = static_cast<int>((cmd.extra >> PARADROP_COUNT_SHIFT) & 0xFFu);
                if (owner) order_paradrop(owner->faction_id, static_cast<UnitType>(cmd.extra & 0xFFu), build_x, build_y, stick == 0 ? 1 : stick);
                break;
            }
            if ((cmd.extra & NAVAL_ORDER_FLAG) != 0) {
                const auto* owner = world_.components.get_component<Faction>(cmd.entity_id);
                if (owner) order_naval_unit(owner->faction_id, static_cast<UnitType>(cmd.extra & 0xFFu));
                break;
            }
            if ((cmd.extra & SEA_DELIVERY_ORDER_FLAG) != 0) {
                const auto* owner = world_.components.get_component<Faction>(cmd.entity_id);
                if (owner) order_sea_delivery(owner->faction_id, static_cast<UnitType>(cmd.extra & 0xFFu), (cmd.extra >> 8) & 0xFFu);
                break;
            }
            if ((cmd.extra & (ROAD_DELIVERY_ORDER_FLAG | RAIL_DELIVERY_ORDER_FLAG)) != 0) {
                const auto* owner = world_.components.get_component<Faction>(cmd.entity_id);
                if (owner) order_delivery_via(owner->faction_id, static_cast<UnitType>(cmd.extra & 0xFFu),
                    (cmd.extra & ROAD_DELIVERY_ORDER_FLAG) != 0 ? GroundTransport::ROAD : GroundTransport::RAIL);
                break;
            }
            if ((cmd.extra & STRUCTURE_ORDER_FLAG) != 0) {
                const auto* owner = world_.components.get_component<Faction>(cmd.entity_id);
                if (owner) {
                    queue_structure(construction::faction_line(world_.production, owner->faction_id), owner->faction_id,
                                    static_cast<uint8_t>(cmd.extra & 0xFFu), build_x, build_y);
                }
                break;
            }
            const UnitType unit_type = static_cast<UnitType>(cmd.extra);
            build_structure(static_cast<EntityId>(cmd.entity_id), build_x, build_y, unit_type);
            break;
        }
        case static_cast<uint8_t>(CommandType::INSTALL): {
            const InstallationType installation_type = static_cast<InstallationType>(cmd.extra);
            install_fob(static_cast<EntityId>(cmd.entity_id), command_metres(cmd.target_x), command_metres(cmd.target_y),
                        installation_type);
            break;
        }
        case static_cast<uint8_t>(CommandType::REQUISITION): {
            const UnitType unit_type = static_cast<UnitType>(cmd.extra);
            requisition_unit(static_cast<EntityId>(cmd.entity_id), command_metres(cmd.target_x), command_metres(cmd.target_y),
                             unit_type);
            break;
        }
        case static_cast<uint8_t>(CommandType::ENGINEER_BUILD): {
            construction::order_engineer_build({movement_world(), map_view()}, static_cast<EntityId>(cmd.entity_id),
                                 static_cast<uint16_t>(cmd.extra & 0xFFFFu), command_metres(cmd.target_x), command_metres(cmd.target_y),
                                 (cmd.extra & ENGINEER_BUILD_QUEUE_FLAG) != 0);
            break;
        }
        case static_cast<uint8_t>(CommandType::QUEUE_UNIT): {
            if (const auto* owner = world_.components.get_component<Faction>(cmd.entity_id)) {
                order_unit(owner->faction_id, static_cast<UnitType>(cmd.extra),
                           command_metres(cmd.target_x), command_metres(cmd.target_y));
            }
            break;
        }
        case static_cast<uint8_t>(CommandType::QUEUE_ROAD): {
            if (const auto* owner = world_.components.get_component<Faction>(cmd.entity_id)) {
                queue_road(static_cast<EntityId>(cmd.entity_id), owner->faction_id,
                           command_metres(cmd.target_x), command_metres(cmd.target_y),
                           command_metres(static_cast<int16_t>(cmd.extra >> 16)),
                           command_metres(static_cast<int16_t>(cmd.extra & 0xFFFFu)));
            }
            break;
        }
        case static_cast<uint8_t>(CommandType::DESTROY_SITE): {
            destroy_resource_site(static_cast<EntityId>(cmd.entity_id), command_metres(cmd.target_x),
                                  command_metres(cmd.target_y));
            break;
        }
        case static_cast<uint8_t>(CommandType::SELECT_REINFORCEMENT_ZONE): {
            if (const auto* owner = world_.components.get_component<Faction>(cmd.entity_id)) {
                select_reinforcement_delivery_zone(owner->faction_id, command_metres(cmd.target_x),
                                                   command_metres(cmd.target_y));
            }
            break;
        }
        case static_cast<uint8_t>(CommandType::REQUEST_REINFORCEMENT): {
            if (const auto* owner = world_.components.get_component<Faction>(cmd.entity_id)) request_reinforcement_delivery(owner->faction_id);
            break;
        }
        case static_cast<uint8_t>(CommandType::HARVEST): {
            if ((cmd.extra & POWER_ORDER_FLAG) != 0) environment::order_power_work(power_command_world(), static_cast<EntityId>(cmd.entity_id), cmd.extra);
            else harvest_resource(static_cast<EntityId>(cmd.entity_id), command_metres(cmd.target_x), command_metres(cmd.target_y));
            break;
        }
        case static_cast<uint8_t>(CommandType::RETURN): {
            return_unit(static_cast<EntityId>(cmd.entity_id));
            break;
        }
        case static_cast<uint8_t>(CommandType::DEFEND): {
            defend_area(static_cast<EntityId>(cmd.entity_id), command_metres(cmd.target_x), command_metres(cmd.target_y));
            break;
        }
        case static_cast<uint8_t>(CommandType::PATROL): {
            patrol_unit(static_cast<EntityId>(cmd.entity_id), command_metres(cmd.target_x), command_metres(cmd.target_y));
            break;
        }
        default:
            break;
    }
}

}  // namespace rts
