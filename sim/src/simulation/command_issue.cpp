// Issuing commands: the issuers queue orders for the next tick, and their refusals say, without
// changing anything, why one would not be accepted now.
#include "territory/installations.hpp"
#include "simulation/simulation.hpp"
#include <algorithm>
#include <limits>
#include "data/balance_rules.hpp"
#include "ecs/components/faction.hpp"
#include "mow/sim/trig.hpp"
#include "production/engineer_orders.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/movement_tuning.hpp"
#include "simulation/legacy_float.hpp"
#include "simulation/number_types.hpp"

namespace rts {

namespace {
// The most rings of build cells a site search looks through.
constexpr std::int64_t kMostSnapRings = 64;
// Far beyond any theatre: nothing is searched there, and no sum below can overflow.
constexpr Fixed kFarthestSnapMeters = Fixed::from_raw(INT64_C(10000000) * Fixed::kOneRaw);
}  // namespace

size_t Simulation::issue_ground_transport_command(FactionId faction, UnitType type, GroundTransport mode) {
    if (mode != GroundTransport::ROAD && mode != GroundTransport::RAIL) return 0;
    if (!delivery_refusal_via(faction, type, mode).empty()) return 0;
    const EntityId post = construction::faction_line(world_.production, faction);
    if (post == INVALID_ENTITY) return 0;
    const uint32_t flag = mode == GroundTransport::ROAD ? ROAD_DELIVERY_ORDER_FLAG : RAIL_DELIVERY_ORDER_FLAG;
    return issue_commands({post}, faction, CommandType::BUILD, Fixed::zero(), Fixed::zero(), flag | static_cast<uint32_t>(type));
}

size_t Simulation::issue_naval_command(FactionId faction, UnitType type) {
    if (!naval_order_refusal(faction, type).empty()) return 0;
    const EntityId post = construction::faction_line(world_.production, faction);
    if (post == INVALID_ENTITY) return 0;
    return issue_commands({post}, faction, CommandType::BUILD, Fixed::zero(), Fixed::zero(), NAVAL_ORDER_FLAG | static_cast<uint32_t>(type));
}

size_t Simulation::issue_sea_delivery_command(FactionId faction, UnitType type, uint32_t port_id) {
    if (port_id > 255 || !sea_delivery_refusal(faction, type, port_id).empty()) return 0;
    const EntityId post = construction::faction_line(world_.production, faction);
    if (post == INVALID_ENTITY) return 0;
    return issue_commands({post}, faction, CommandType::BUILD, Fixed::zero(), Fixed::zero(),
        SEA_DELIVERY_ORDER_FLAG | (port_id << 8) | static_cast<uint32_t>(type));
}

size_t Simulation::issue_fuel_shipment_command(FactionId faction, bool by_sea) {
    const EntityId post = construction::faction_line(world_.production, faction);
    if (post == INVALID_ENTITY) return 0;
    return issue_commands({post}, faction, CommandType::BUILD, Fixed::zero(), Fixed::zero(),
        FUEL_SHIPMENT_ORDER_FLAG | (by_sea ? SEA_DELIVERY_ORDER_FLAG : 0u));
}

size_t Simulation::issue_paradrop_command(FactionId faction, UnitType type, Fixed x, Fixed y, int count) {
    const EntityId post = construction::faction_line(world_.production, faction);
    if (post == INVALID_ENTITY || count < 1 || count > balance_rules().transport.max_paradrop_stick) return 0;
    return issue_commands({post}, faction, CommandType::BUILD, x, y,
        PARADROP_ORDER_FLAG | (static_cast<uint32_t>(count) << PARADROP_COUNT_SHIFT) | static_cast<uint32_t>(type));
}

size_t Simulation::submit_commands(const std::vector<InputCommand>& commands) {
    if (commands.empty() || commands.size() > MAX_COMMANDS_PER_TICK) return 0;
    if (world_.commands.local_command_count() + commands.size() > MAX_COMMANDS_PER_TICK * 2) return 0;
    std::vector<EntityId> ids;
    ids.reserve(commands.size());
    for (const auto& command : commands) {
        if (!validate_command(command, world_.run.tick + 1)) return 0;
        ids.push_back(command.entity_id);
    }
    std::sort(ids.begin(), ids.end());   // total-order: plain ids, equal ones cannot be told apart
    if (std::adjacent_find(ids.begin(), ids.end()) != ids.end()) return 0;
    if (order_sink_ && !in_tick_) return order_sink_(commands) ? commands.size() : 0;
    bool success = world_.commands.inject_local_commands(commands);
    return success ? commands.size() : 0;
}

std::vector<InputCommand> Simulation::encode_orders(const std::function<void()>& issue) {
    std::vector<InputCommand> encoded;
    // Put back whatever was there, however `issue` leaves.
    struct Restore {
        Simulation& simulation;
        OrderSink before;
        ~Restore() { simulation.set_order_sink(std::move(before)); }
    } restore{*this, set_order_sink([&encoded](const std::vector<InputCommand>& commands) {
        encoded.insert(encoded.end(), commands.begin(), commands.end());
        return true;
    })};
    issue();
    return encoded;
}

bool Simulation::encode_command_steps(Fixed metres, int16_t& steps) const {
    const std::int64_t scaled =
        (legacy::Single::from_fixed(metres) * legacy::Single::from_int(world_.run.command_position_scale)).round_int();
    if (scaled < std::numeric_limits<int16_t>::min() || scaled > std::numeric_limits<int16_t>::max()) return false;
    steps = static_cast<int16_t>(scaled);
    return true;
}

size_t Simulation::issue_commands(const std::vector<EntityId>& entities, FactionId player,
                                 CommandType type, Fixed x, Fixed y, uint32_t extra) {
    int16_t encoded_x, encoded_y;
    if (!encode_command_steps(x, encoded_x) || !encode_command_steps(y, encoded_y) || entities.size() > MAX_COMMANDS_PER_TICK) return 0;
    std::vector<InputCommand> commands;
    commands.reserve(entities.size());
    for (auto id : entities) {
        InputCommand command{};
        command.entity_id = id;
        command.player_id = static_cast<uint8_t>(player);
        command.cmd_type = static_cast<uint8_t>(type);
        command.tick_id = world_.run.tick + 1;
        command.target_x = encoded_x;
        command.target_y = encoded_y;
        command.extra = extra;
        commands.push_back(command);
    }
    return submit_commands(commands);
}

size_t Simulation::issue_move_commands(const std::vector<EntityId>& ids, FactionId player,
                                      Fixed x, Fixed y, Fixed spacing, bool queued) {
    int16_t spacing_steps = 0;
    if (spacing < movement::tuning().minimum_formation_spacing ||
        spacing > movement::tuning().maximum_formation_spacing || !encode_command_steps(spacing, spacing_steps)) return 0;
    return issue_commands(ids, player, CommandType::MOVE, x, y,
                          static_cast<uint32_t>(spacing_steps) | (queued ? MOVE_QUEUE_FLAG : 0u));
}

size_t Simulation::issue_stop_commands(const std::vector<EntityId>& ids, FactionId player) {
    return issue_commands(ids, player, CommandType::STOP);
}

size_t Simulation::issue_attack_commands(const std::vector<EntityId>& ids, FactionId player, EntityId target) {
    return issue_commands(ids, player, CommandType::ATTACK, Fixed::zero(), Fixed::zero(), target);
}

size_t Simulation::issue_return_commands(const std::vector<EntityId>& ids, FactionId player) {
    return issue_commands(ids, player, CommandType::RETURN);
}

size_t Simulation::issue_build_commands(const std::vector<EntityId>& ids, FactionId player,
                                       Fixed x, Fixed y, int64_t unit_type) {
    if (unit_type < 0 || unit_type > 255) return 0;
    return issue_commands(ids, player, CommandType::BUILD, x, y, static_cast<uint32_t>(unit_type));
}

size_t Simulation::issue_structure_command(EntityId engineer, FactionId faction, uint8_t structure_type,
                                           Fixed x, Fixed y) {
    if (structure_type > 3) return 0;
    return issue_commands({engineer}, faction, CommandType::BUILD, x, y, STRUCTURE_ORDER_FLAG | structure_type);
}

std::string Simulation::structure_order_refusal(FactionId faction, uint8_t structure_type, Fixed x, Fixed y) const {
    if (structure_type > 3) return "UNKNOWN STRUCTURE";
    const EntityId line = construction::faction_line(world_.production, faction);
    if (line == INVALID_ENTITY) return "NO COMMAND POST";
    const construction::GridFootprint cells = snap_structure_site(structure_type, x, y);
    const StructureSite site = assess_structure_site(structure_type, cells.x, cells.y);
    if (!site.buildable) return "SITE NOT BUILDABLE";
    if (!construction::can_queue_structure(world_.production, line, faction, structure_type, site.material, site.fuel, site.earthworks ? 1 : 0)) {
        return "CANNOT AFFORD OR QUEUE THIS STRUCTURE";
    }
    return {};
}

size_t Simulation::issue_faction_structure_command(FactionId faction, uint8_t structure_type, Fixed x, Fixed y) {
    if (!structure_order_refusal(faction, structure_type, x, y).empty()) return 0;
    return issue_commands({construction::faction_line(world_.production, faction)}, faction, CommandType::BUILD, x, y,
                          STRUCTURE_ORDER_FLAG | structure_type);
}

std::string Simulation::unit_order_refusal(FactionId faction, UnitType type) const {
    if (needs_delivery(type)) return delivery_refusal(faction, type);
    const EntityId line = construction::faction_line(world_.production, faction);
    if (line == INVALID_ENTITY) return "NO COMMAND POST";
    if (!construction::can_queue_unit(world_.production, line, faction, type)) return "CANNOT QUEUE THIS UNIT";
    return {};
}

size_t Simulation::issue_queue_unit_command(FactionId faction, UnitType type, Fixed x, Fixed y) {
    if (!unit_order_refusal(faction, type).empty()) return 0;
    return issue_commands({construction::faction_line(world_.production, faction)}, faction, CommandType::QUEUE_UNIT, x, y,
                          static_cast<uint32_t>(type));
}

std::string Simulation::road_order_refusal(EntityId engineer, FactionId owner, Fixed start_x, Fixed start_y,
                                           Fixed end_x, Fixed end_y) const {
    if (!world_.entities.is_alive(engineer) || world_.components.get_component<GroundSteering>(engineer) == nullptr) {
        return "NO AVAILABLE ENGINEER";
    }
    const auto* faction = world_.components.get_component<Faction>(engineer);
    if (!faction || faction->faction_id != owner) return "NOT THIS SIDE'S ENGINEER";
    if (!validate_road_placement(start_x, start_y, end_x, end_y)) return "ROAD CANNOT RUN THERE";
    const auto* funds = economy::tactical_resources(world_.production, construction::faction_storage(world_.production, owner));
    if (!funds || funds->materials.current < get_road_settings().material_cost) return "INSUFFICIENT MATERIALS";
    return {};
}

size_t Simulation::issue_queue_road_command(EntityId engineer, FactionId owner, Fixed start_x, Fixed start_y,
                                            Fixed end_x, Fixed end_y) {
    if (!road_order_refusal(engineer, owner, start_x, start_y, end_x, end_y).empty()) return 0;
    // The end point rides in `extra` as two int16 at the command scale.
    int16_t ex = 0, ey = 0;
    if (!encode_command_steps(end_x, ex) || !encode_command_steps(end_y, ey)) return 0;
    return issue_commands({engineer}, owner, CommandType::QUEUE_ROAD, start_x, start_y,
                          (static_cast<uint32_t>(static_cast<uint16_t>(ex)) << 16) | static_cast<uint32_t>(static_cast<uint16_t>(ey)));
}

std::string Simulation::destroy_site_refusal(EntityId entity, Fixed at_x, Fixed at_y) const {
    if (!world_.components.get_component<Faction>(entity)) return "NO SUCH UNIT";
    if (const EntityId depot = economy::fuel_depot_at(world_.production, at_x, at_y); depot != INVALID_ENTITY) {
        const auto* position = world_.components.get_component<Position>(entity);
        const auto& node = world_.production.resource_nodes.at(depot);
        if (!position || !motion::within(node.x - position->x, node.y - position->y,
                                         balance_rules().fuel.depot_capture_radius)) return "TOO FAR FROM THE DEPOT";
    }
    if (economy::resource_site_at(world_.production, at_x, at_y) == INVALID_ENTITY) return "NO SITE THERE";
    return {};
}

size_t Simulation::issue_destroy_site_command(EntityId entity, FactionId faction, Fixed x, Fixed y) {
    if (!destroy_site_refusal(entity, x, y).empty()) return 0;
    return issue_commands({entity}, faction, CommandType::DESTROY_SITE, x, y);
}

std::string Simulation::reinforcement_zone_refusal(FactionId player, Fixed x, Fixed y) const {
    if (player != world_.reinforcement_delivery.owner()) return "NOT THIS SIDE'S DELIVERY";
    if (!world_.reinforcement_delivery.can_select_airfield()) return "NO DELIVERY TO SELECT FOR";
    Fixed airfield_x, airfield_y;
    if (!territory::active_installation_position_near(world_.territory, player, InstallationType::AIRFIELD, x, y,
                                                                    balance_rules().reinforcement.airfield_pick_reach, airfield_x, airfield_y)) {
        return "SELECT A FRIENDLY AIRFIELD";
    }
    return {};
}

size_t Simulation::issue_reinforcement_zone_command(FactionId player, Fixed x, Fixed y) {
    if (!reinforcement_zone_refusal(player, x, y).empty()) return 0;
    return issue_commands({construction::faction_line(world_.production, player)}, player, CommandType::SELECT_REINFORCEMENT_ZONE, x, y);
}

std::string Simulation::reinforcement_request_refusal(FactionId player) const {
    if (player != world_.reinforcement_delivery.owner()) return "NOT THIS SIDE'S DELIVERY";
    const auto& package = world_.reinforcement_delivery.package();
    const EntityId line = construction::faction_line(world_.production, player);
    const auto storage = world_.production.storages.find(line);
    const bool funded = storage != world_.production.storages.end() &&
        storage->second.tactical.materials.current >= package.material_cost;
    return world_.reinforcement_delivery.request_refusal(funded, !at_unit_cap(player));
}

size_t Simulation::issue_reinforcement_request_command(FactionId player) {
    if (!reinforcement_request_refusal(player).empty()) return 0;
    return issue_commands({construction::faction_line(world_.production, player)}, player, CommandType::REQUEST_REINFORCEMENT);
}

std::string Simulation::engineer_build_refusal(EntityId engineer, FactionId faction, uint16_t build_type, Fixed x, Fixed y) const {
    if (!is_construction_unit(engineer)) return "NOT A CONSTRUCTION UNIT";
    const auto* owner = world_.components.get_component<Faction>(engineer);
    if (!owner || owner->faction_id != faction) return "NOT THIS SIDE'S ENGINEER";
    if (build_type >= 100) {
        // Judged where the order will put it: snapped to the build grid.
        const construction::GridFootprint site = snap_structure_site(static_cast<uint8_t>(build_type - 100), x, y);
        if (site.cells_x == 0) return "UNKNOWN STRUCTURE";
        const std::string refusal = structure_order_refusal(faction, static_cast<uint8_t>(build_type - 100), site.x, site.y);
        if (!refusal.empty()) return refusal;
        if (construction::overlaps_builds(map_view(), waiting_builds(engineer), static_cast<uint8_t>(build_type - 100), site.x, site.y)) {
            return "SITE TAKEN BY A WAITING BUILD";
        }
        return {};
    }
    if (build_type > 255) return "UNKNOWN BUILD";
    return unit_order_refusal(faction, static_cast<UnitType>(build_type));
}

size_t Simulation::issue_engineer_build_command(EntityId engineer, FactionId faction, uint16_t build_type, Fixed x, Fixed y, bool queued) {
    if (!engineer_build_refusal(engineer, faction, build_type, x, y).empty()) return 0;
    return issue_commands({engineer}, faction, CommandType::ENGINEER_BUILD, x, y,
                          static_cast<uint32_t>(build_type) | (queued ? ENGINEER_BUILD_QUEUE_FLAG : 0u));
}

std::deque<PendingBuild> Simulation::waiting_builds(EntityId engineer) const {
    std::deque<PendingBuild> waiting;
    if (const auto* builds = world_.components.get_component<EngineerBuilds>(engineer))
        waiting.assign(builds->list.begin(), builds->list.end());
    for (const InputCommand& cmd : world_.commands.get_local_commands()) {
        if (static_cast<EntityId>(cmd.entity_id) != engineer ||
            cmd.cmd_type != static_cast<uint8_t>(CommandType::ENGINEER_BUILD)) continue;
        if ((cmd.extra & ENGINEER_BUILD_QUEUE_FLAG) == 0) waiting.clear();
        PendingBuild build;
        build.build_type = static_cast<uint16_t>(cmd.extra & 0xFFFFu);
        build.target = Position{command_metres(cmd.target_x), command_metres(cmd.target_y), Fixed::zero()};
        waiting.push_back(build);
    }
    return waiting;
}

bool Simulation::structure_site_occupied(EntityId engineer, uint8_t structure_type, Fixed x, Fixed y) const {
    const construction::GridFootprint site = snap_structure_site(structure_type, x, y);
    return structure_site_claimed(structure_type, site.x, site.y) ||
           construction::overlaps_builds(map_view(), waiting_builds(engineer), structure_type, site.x, site.y);
}

std::optional<Simulation::SitePlace> Simulation::resolve_structure_site(EntityId engineer, uint8_t structure_type,
                                                                        Fixed x, Fixed y, Fixed tolerance) const {
    if (mow::sim::abs(x) > kFarthestSnapMeters || mow::sim::abs(y) > kFarthestSnapMeters) return std::nullopt;
    const construction::BuildGrid grid = build_grid();
    const construction::GridFootprint pointed = construction::snap_structure(grid, structure_type, x, y);
    if (pointed.cells_x == 0) return std::nullopt;
    const std::deque<PendingBuild> waiting = waiting_builds(engineer);
    const auto occupied = [&](const construction::GridFootprint& site) {
        return structure_site_claimed(structure_type, site.x, site.y) ||
               construction::overlaps_builds(map_view(), waiting, structure_type, site.x, site.y);
    };
    // An occupied spot stays under the cursor: the player is pointing at a structure.
    if (occupied(pointed)) return std::nullopt;
    if (validate_structure_placement(structure_type, pointed.x, pointed.y)) return SitePlace{pointed.x, pointed.y, false};
    if (tolerance <= Fixed::zero() || tolerance > kFarthestSnapMeters) return std::nullopt;
    // Rings of build cells out to the tolerance; each ring by row (north first), then by column
    // (west first), so ties break the same way everywhere.
    const Fixed cell = grid.cell();
    const std::int64_t rings = cell > Fixed::zero() ? std::min<std::int64_t>((tolerance.raw() / cell.raw()), kMostSnapRings) : 0;
    for (std::int64_t ring = 1; ring <= rings; ++ring) {
        for (std::int64_t row = -ring; row <= ring; ++row) {
            for (std::int64_t column = -ring; column <= ring; ++column) {
                if (std::max(row < 0 ? -row : row, column < 0 ? -column : column) != ring) continue;
                const construction::GridFootprint site = construction::structure_at_cells(
                    grid, structure_type, pointed.first_x + column, pointed.first_y + row);
                if (!occupied(site) && validate_structure_placement(structure_type, site.x, site.y)) {
                    return SitePlace{site.x, site.y, true};
                }
            }
        }
    }
    return std::nullopt;
}

size_t Simulation::issue_harvest_commands(const std::vector<EntityId>& ids, FactionId player, Fixed x, Fixed y) {
    return issue_commands(ids, player, CommandType::HARVEST, x, y);
}

size_t Simulation::issue_defend_commands(const std::vector<EntityId>& ids, FactionId player, Fixed x, Fixed y) {
    return issue_commands(ids, player, CommandType::DEFEND, x, y);
}

size_t Simulation::issue_install_commands(const std::vector<EntityId>& ids, FactionId player,
                                          Fixed x, Fixed y, InstallationType installation_type) {
    if (installation_type != InstallationType::FORWARD_OPERATING_BASE) return 0;
    return issue_commands(ids, player, CommandType::INSTALL, x, y,
                          static_cast<uint32_t>(installation_type));
}

size_t Simulation::issue_power_command(EntityId unit, FactionId faction, PowerOrder order, uint32_t target) {
    if (!power_order_refusal(unit, order, target).empty()) return 0;
    return issue_commands({unit}, faction, CommandType::HARVEST, Fixed::zero(), Fixed::zero(), power_order_extra(order, target));
}

}  // namespace rts
