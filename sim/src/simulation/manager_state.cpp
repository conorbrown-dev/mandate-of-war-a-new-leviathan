// State writers for the managers that own their own tables: power, ports,
// control points, reinforcement, requisition, roads, terrain, territory,
// logistics, pathfinding grids, the spatial index and the vision maps.
//
// Each writes every field that can change what happens next, field by field,
// little-endian, tables in ascending key order. They are members of their
// classes (the fields are private) defined here so one file shows the whole
// picture. Each write() has its mirror read() further down, used by Simulation::read_full_state.
//
// Not written, and why:
//  - Pathfinding flow-field cache: a pure function of the walkable grid and
//    costs, regenerated on demand; eviction never changes a result.
//  - The logistics caches' hit and miss counters: diagnostics.
//  - VisionMap terrain heights: resampled from Terrain whenever its revision
//    changes. The visible cells ARE written: they are only refreshed every
//    few ticks, so between refreshes they decide what units may target.
#include <algorithm>
#include <vector>

#include "simulation/number_types.hpp"
#include "ecs/component_manager.hpp"
#include "ecs/components/territorial_control.hpp"
#include "logistics/logistics.hpp"
#include "mow/sim/bytes.hpp"
#include "pathfinding/pathfinding.hpp"
#include "production/requisition_system.hpp"
#include "simulation/control_point_battle.hpp"
#include "simulation/ports.hpp"
#include "simulation/power_grid.hpp"
#include "simulation/reinforcement_delivery.hpp"
#include "simulation/road_network.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/scenario_definition.hpp"
#include "simulation/terrain.hpp"
#include "simulation/vision_map.hpp"
#include "spatial/spatial_grid.hpp"
#include "util/state_io.hpp"

namespace rts {

namespace {
using mow::sim::ByteReader;
using mow::sim::ByteWriter;
using state_io::get_fixed;
using state_io::put_fixed;
using state_io::get_ids;
using state_io::get_string;
using state_io::plausible;
using state_io::get_amount;
using state_io::put_amount;
using state_io::put_string;

// An enum is one byte on the wire and must be below `count`.
template<typename E>
bool get_enum(ByteReader& in, E& value, uint8_t count) {
    const uint8_t raw = in.u8();
    if (raw >= count) return false;
    value = static_cast<E>(raw);
    return true;
}

constexpr uint8_t kFactionValues = 3;  // FactionId has three values today
}  // namespace

void PowerGrid::write(ByteWriter& out) const {
    out.u32(static_cast<uint32_t>(nodes_.size()));
    for (const auto& [id, node] : nodes_) {
        out.u32(id);
        out.u32(node.id);
        out.u8(static_cast<uint8_t>(node.kind));
        put_fixed(out, node.x); put_fixed(out, node.y);
        out.i32(node.owner);
        put_amount(out, node.output_mw); put_amount(out, node.demand_mw);
    }
    out.u32(static_cast<uint32_t>(lines_.size()));
    for (const auto& [id, line] : lines_) {
        out.u32(id);
        out.u32(line.id); out.u32(line.from); out.u32(line.to);
        out.u8(static_cast<uint8_t>(line.kind));
        out.i32(line.owner);
        out.boolean(line.intact);
        out.u32(static_cast<uint32_t>(line.path.size()));
        for (const auto& point : line.path) { put_fixed(out, point[0]); put_fixed(out, point[1]); }
        put_fixed(out, line.length);
        put_fixed(out, line.cut_x); put_fixed(out, line.cut_y);
        out.u32(line.repair_ticks_left);
        out.i32(line.repair_faction);
    }
    for (const Amount demand : structure_demand_) put_amount(out, demand);
}

void PortNetwork::write(ByteWriter& out) const {
    out.u32(static_cast<uint32_t>(ports_.size()));
    for (const auto& [id, port] : ports_) {
        out.u32(id);
        out.u32(port.id);
        put_fixed(out, port.x); put_fixed(out, port.y);
        put_fixed(out, port.berth_x); put_fixed(out, port.berth_y);
        put_fixed(out, port.entry_x); put_fixed(out, port.entry_y);
        out.i32(port.owner);
        out.i32(port.claimant);
        out.u32(port.hold_ticks);
        put_amount(out, port.hp);
        out.boolean(port.destroyed);
        out.u32(port.entity);
    }
}

void ControlPointBattle::write(ByteWriter& out) const {
    out.u8(static_cast<uint8_t>(player_));
    out.u8(static_cast<uint8_t>(enemy_));
    out.u8(static_cast<uint8_t>(result_));
    out.i32(hold_elapsed_ticks_);
    out.i32(hold_duration_ticks_);
    out.boolean(player_has_held_all_points_);
    out.u32(static_cast<uint32_t>(points_.size()));
    for (const ControlPointSnapshot& point : points_) {
        put_fixed(out, point.definition.x); put_fixed(out, point.definition.y);
        put_fixed(out, point.definition.radius);
        out.u8(static_cast<uint8_t>(point.state));
        out.u32(point.capture.bits());
        out.u32(point.friendly_units);
        out.u32(point.enemy_units);
    }
}

void ReinforcementDelivery::write(ByteWriter& out) const {
    out.u8(static_cast<uint8_t>(state_));
    out.u8(static_cast<uint8_t>(owner_));
    put_fixed(out, zone_x_); put_fixed(out, zone_y_); put_fixed(out, zone_radius_);
    put_fixed(out, selected_x_); put_fixed(out, selected_y_);
    out.u32(elapsed_ticks_);
    out.boolean(delivery_completed_);
    put_string(out, reason_);
    out.u8(static_cast<uint8_t>(package_.unit_type));
    put_amount(out, package_.material_cost);
    out.u32(package_.delivery_ticks);
}

void write_requisitions(ByteWriter& out, const RequisitionState& state) {
    out.u32(state.next_order_id);
    out.u32(static_cast<uint32_t>(state.orders.size()));
    for (const RequisitionOrder& order : state.orders) {  // order of request is the state
        out.u32(order.order_id);
        out.u8(static_cast<uint8_t>(order.unit_type));
        out.u8(static_cast<uint8_t>(order.faction_id));
        put_fixed(out, order.destination_x); put_fixed(out, order.destination_y);
        out.u32(order.destination_entity_id);
        out.u32(order.produced_unit_id);
        out.u32(order.tick_ordered);
        out.u32(order.tick_estimated_completion);
        out.boolean(order.in_progress);
        out.boolean(order.completed);
        out.boolean(order.cancelled);
    }
}

void RoadNetwork::write(ByteWriter& out) const {
    out.u32(next_id_);
    out.u32(static_cast<uint32_t>(segments_.size()));
    for (const RoadSegment& segment : segments_) {
        out.u32(segment.id);
        out.u32(segment.engineer);
        out.u8(static_cast<uint8_t>(segment.owner));
        out.i64(segment.start_x.raw()); out.i64(segment.start_y.raw());
        out.i64(segment.end_x.raw()); out.i64(segment.end_y.raw());
        out.i64(segment.width.raw());
        out.u32(segment.done_ticks);
        out.u32(segment.total_ticks);
        state_io::put_ids(out, segment.connected_segments);
        out.boolean(segment.completed);
    }
}

void Terrain::write(ByteWriter& out) const {
    out.i64(world_width_.raw());
    out.i64(world_height_.raw());
    out.u32(revision_);
    out.u32(static_cast<uint32_t>(heights_.size()));
    for (const Fixed height : heights_) out.i64(height.raw());
}

void write_territory(ByteWriter& out, const TerritoryState& state, const CapabilityTable& unit_capabilities) {
    out.u32(static_cast<uint32_t>(state.installations.size()));
    for (const InstallationData& item : state.installations) {
        put_fixed(out, item.x); put_fixed(out, item.y);
        out.u8(static_cast<uint8_t>(item.type));
        out.u8(static_cast<uint8_t>(item.faction));
        out.u32(item.built_tick);
        out.boolean(item.constructing);
        out.u32(item.construction_ticks);
        put_amount(out, item.construction_cost);
        out.u32(item.construction_started_tick);
    }
    out.u32(static_cast<uint32_t>(unit_capabilities.size()));
    for (const auto& [unit, capabilities] : unit_capabilities) {   // ascending id
        out.u32(unit);
        out.u32(static_cast<uint32_t>(capabilities.size()));
        for (const SeizureCapability capability : capabilities) out.u8(static_cast<uint8_t>(capability));
    }
    out.u32(static_cast<uint32_t>(state.zones.size()));
    for (const ZoneData& zone : state.zones) {
        put_fixed(out, zone.center_x); put_fixed(out, zone.center_y);
        put_fixed(out, zone.radius);
        out.u8(static_cast<uint8_t>(zone.type));
        out.u8(static_cast<uint8_t>(zone.state));
        out.u8(static_cast<uint8_t>(zone.controlling_faction));
        out.u32(zone.entry_tick);
        out.u32(zone.last_update_tick);
        put_fixed(out, zone.security_score);
        put_fixed(out, zone.progress_value);
        out.u32(zone.state_entry_tick);
        state_io::put_ids(out, zone.assigned_units);
    }
}

void write_logistics(ByteWriter& out, const LogisticsState& state, const ComponentManager* components) {
    const auto put_queue = [&out](const std::deque<EntityId>& queue) {
        out.u32(static_cast<uint32_t>(queue.size()));
        for (const EntityId id : queue) out.u32(id);
    };
    // The entities that have each of the two components, ascending by id.
    std::vector<EntityId> decks, returns;
    if (components) {
        for (const EntityId id : components->view<FlightDeckOperations>()) decks.push_back(id);
        for (const EntityId id : components->view<SafeReturnCacheEntry>()) returns.push_back(id);
    }
    out.u32(static_cast<uint32_t>(decks.size()));
    for (const EntityId facility : decks) {
        const FlightDeckOperations& operations = *components->get_component<FlightDeckOperations>(facility);
        out.u32(facility);
        put_queue(operations.takeoff_queue);
        put_queue(operations.landing_queue);
        out.u32(static_cast<uint32_t>(operations.active.size()));
        for (const RunwayOperation& operation : operations.active) {
            out.u32(operation.aircraft_id);
            out.u8(static_cast<uint8_t>(operation.type));
            out.u32(operation.remaining_ticks);
        }
        state_io::put_ids(out, operations.recovering);
        state_io::put_ids(out, operations.stored_aircraft);
    }
    out.u32(static_cast<uint32_t>(state.recovery_facilities_by_type.size()));
    for (const auto& [type, facilities] : state.recovery_facilities_by_type) {
        out.i32(static_cast<int32_t>(type));
        state_io::put_ids(out, facilities);
    }
    out.u32(static_cast<uint32_t>(state.intelligence_memory.size()));
    for (const auto& [id, intel] : state.intelligence_memory) {
        out.u32(id);
        out.u32(intel.entity_id);
        put_fixed(out, intel.last_x); put_fixed(out, intel.last_y);
        out.u32(intel.last_seen_tick);
        out.u32(intel.fresh_ticks_left);
        out.i32(static_cast<int32_t>(intel.saved_confidence()));
        out.boolean(intel.currently_observed);
    }
    out.u64(state.facility_revision);
    out.u64(state.crashed_aircraft_count);
    out.u64(state.stranded_naval_count);
    // These two caches are NOT pure memoization: an estimate is reused while
    // the aircraft stays within SAFE_RETURN_CACHE_DISTANCE, so a cold cache can
    // answer differently from a warm one. Until that is removed or made exact
    // they are state.
    out.u32(static_cast<uint32_t>(state.facility_lookup_cache.size()));
    for (const auto& [key, entry] : state.facility_lookup_cache) {
        out.i32(key.x); out.i32(key.y);
        out.i32(static_cast<int32_t>(key.type));
        out.i32(key.faction);
        out.u32(entry.facility_id);
        out.u64(entry.facility_revision);
        put_fixed(out, entry.origin_x); put_fixed(out, entry.origin_y);
        state_io::put_optional_fixed(out, entry.stable_radius);
    }
    out.u32(static_cast<uint32_t>(returns.size()));
    for (const EntityId id : returns) {
        const SafeReturnCacheEntry& entry = *components->get_component<SafeReturnCacheEntry>(id);
        out.u32(id);
        put_fixed(out, entry.x); put_fixed(out, entry.y);
        put_fixed(out, entry.facility_x); put_fixed(out, entry.facility_y);
        put_fixed(out, entry.cruise_speed);
        put_amount(out, entry.energy_rate); put_amount(out, entry.material_rate);
        out.u64(entry.facility_revision);
        out.u32(entry.estimate.facility_id);
        state_io::put_optional_fixed(out, entry.estimate.distance);
        put_amount(out, entry.estimate.energy_cost);
        put_amount(out, entry.estimate.material_cost);
        state_io::put_optional_fixed(out, entry.estimate.flight_time_ms);
        out.boolean(entry.estimate.safe);
    }
}

void Pathfinding::write(ByteWriter& out) const {
    out.i32(grid_width_);
    out.i32(grid_height_);
    out.i64(cell_size_.raw());
    out.i64(origin_x_.raw());
    out.i64(origin_y_.raw());
    out.u32(static_cast<uint32_t>(walkable_.size()));
    uint8_t packed = 0;
    int bits = 0;
    for (const bool cell : walkable_) {
        packed = static_cast<uint8_t>(packed | ((cell ? 1u : 0u) << bits));
        if (++bits == 8) { out.u8(packed); packed = 0; bits = 0; }
    }
    if (bits != 0) out.u8(packed);
    out.u32(static_cast<uint32_t>(traversal_costs_.size()));
    for (const Fixed cost : traversal_costs_) out.i64(cost.raw());
}

void SpatialGrid::write(ByteWriter& out) const {
    out.i64(cell_size_.raw());
    // Cells go out in ascending key order and the entities inside a cell in ascending id: queries
    // return sorted ids, so arrival order is history and not part of the state. The cells are
    // worked out from the positions here, since inside the grid units are kept in finer buckets.
    std::vector<std::pair<CellKey, EntityId>> listed;
    listed.reserve(count_);
    for (size_t id = 0; id < slots_.size(); ++id) {
        const Slot& slot = slots_[id];
        if (slot.present) listed.emplace_back(cell_key(slot.x, slot.y), static_cast<EntityId>(id));
    }
    std::sort(listed.begin(), listed.end());   // total-order: ids are unique
    uint32_t cells = 0;
    for (size_t i = 0; i < listed.size(); ++i)
        if (i == 0 || listed[i].first != listed[i - 1].first) ++cells;
    out.u32(cells);
    std::vector<EntityId> members;
    for (size_t i = 0; i < listed.size();) {
        const CellKey key = listed[i].first;
        members.clear();
        for (; i < listed.size() && listed[i].first == key; ++i) members.push_back(listed[i].second);
        out.i64(key.first);
        out.i64(key.second);
        state_io::put_ids(out, members);
    }
    out.u32(static_cast<uint32_t>(count_));
    for (size_t id = 0; id < slots_.size(); ++id) {
        const Slot& slot = slots_[id];
        if (!slot.present) continue;
        out.u32(static_cast<uint32_t>(id));
        out.i64(slot.x.raw());
        out.i64(slot.y.raw());
    }
}

void VisionMap::write(ByteWriter& out) const {
    out.i32(width_);
    out.i32(height_);
    for (const auto& cells : cells_) {
        out.u32(static_cast<uint32_t>(cells.size()));
        for (const uint8_t cell : cells) out.u8(cell);
    }
    for (const auto& cells : sky_) {
        out.u32(static_cast<uint32_t>(cells.size()));
        for (const uint8_t cell : cells) out.u8(cell);
    }
}

// ---------------------------------------------------------------------------------------------
// Readers. Each takes exactly what the writer above wrote. A count read from a file may not claim
// more elements than bytes remain, an enum must name something, and a table key must agree with
// the id inside its row and not repeat.
// ---------------------------------------------------------------------------------------------

bool PowerGrid::read(ByteReader& in) {
    nodes_.clear();
    lines_.clear();
    structure_demand_ = {};
    const uint32_t node_count = in.u32();
    if (!plausible(in, node_count, 45)) return false;
    for (uint32_t i = 0; i < node_count; ++i) {
        const uint32_t key = in.u32();
        PowerNode node;
        node.id = in.u32();
        if (!get_enum(in, node.kind, 3)) return false;
        node.x = get_fixed(in); node.y = get_fixed(in);
        node.owner = in.i32();
        if (!names_a_side_or_nobody(node.owner)) return false;
        node.output_mw = get_amount(in); node.demand_mw = get_amount(in);
        if (!in.ok() || key != node.id || !nodes_.emplace(key, node).second) return false;
    }
    const uint32_t line_count = in.u32();
    if (!plausible(in, line_count, 58)) return false;
    for (uint32_t i = 0; i < line_count; ++i) {
        const uint32_t key = in.u32();
        PowerLine line;
        line.id = in.u32(); line.from = in.u32(); line.to = in.u32();
        if (!get_enum(in, line.kind, 2)) return false;
        line.owner = in.i32();
        line.intact = in.boolean();
        const uint32_t points = in.u32();
        if (!plausible(in, points, 16)) return false;
        for (uint32_t k = 0; k < points; ++k) {
            const Fixed x = get_fixed(in);
            const Fixed y = get_fixed(in);
            line.path.push_back({x, y});
        }
        line.length = get_fixed(in);
        line.cut_x = get_fixed(in); line.cut_y = get_fixed(in);
        line.repair_ticks_left = in.u32();
        line.repair_faction = in.i32();
        if (!names_a_side_or_nobody(line.owner) || !names_a_side_or_nobody(line.repair_faction)) return false;
        // As add_line guarantees: both ends are nodes of this grid, which supply looks up, and there is
        // a route between them, which the work on a line measures along.
        if (!in.ok() || key != line.id || !nodes_.contains(line.from) || !nodes_.contains(line.to) || line.path.size() < 2 ||
            !lines_.emplace(key, std::move(line)).second) return false;
    }
    for (auto& demand : structure_demand_) demand = get_amount(in);
    return in.ok();
}

bool PortNetwork::read(ByteReader& in) {
    ports_.clear();
    const uint32_t count = in.u32();
    if (!plausible(in, count, 81)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t key = in.u32();
        Port port;
        port.id = in.u32();
        port.x = get_fixed(in); port.y = get_fixed(in);
        port.berth_x = get_fixed(in); port.berth_y = get_fixed(in);
        port.entry_x = get_fixed(in); port.entry_y = get_fixed(in);
        port.owner = in.i32();
        port.claimant = in.i32();
        // A held port's owner becomes the side of the target that stands for it.
        if (!names_a_side_or_nobody(port.owner) || !names_a_side_or_nobody(port.claimant)) return false;
        port.hold_ticks = in.u32();
        port.hp = get_amount(in);
        port.destroyed = in.boolean();
        port.entity = in.u32();
        if (!in.ok() || key != port.id || !ports_.emplace(key, port).second) return false;
    }
    return in.ok();
}

bool ControlPointBattle::read(ByteReader& in) {
    points_.clear();
    if (!get_enum(in, player_, kFactionValues) || !get_enum(in, enemy_, kFactionValues) || !get_enum(in, result_, 4)) return false;
    hold_elapsed_ticks_ = in.i32();
    hold_duration_ticks_ = in.i32();
    player_has_held_all_points_ = in.boolean();
    const uint32_t count = in.u32();
    if (!plausible(in, count, 37)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        ControlPointSnapshot point;
        point.definition.x = get_fixed(in); point.definition.y = get_fixed(in);
        point.definition.radius = get_fixed(in);
        if (!get_enum(in, point.state, 4)) return false;
        const auto capture = legacy::Single::from_bits(in.u32());
        if (!capture) return false;
        point.capture = *capture;
        point.friendly_units = in.u32();
        point.enemy_units = in.u32();
        points_.push_back(point);
    }
    return in.ok();
}

bool ReinforcementDelivery::read(ByteReader& in) {
    if (!get_enum(in, state_, 6) || !get_enum(in, owner_, kFactionValues)) return false;
    zone_x_ = get_fixed(in); zone_y_ = get_fixed(in); zone_radius_ = get_fixed(in);
    selected_x_ = get_fixed(in); selected_y_ = get_fixed(in);
    elapsed_ticks_ = in.u32();
    delivery_completed_ = in.boolean();
    if (!get_string(in, reason_)) return false;
    package_.unit_type = static_cast<UnitType>(in.u8());   // unit types are data-driven
    package_.material_cost = get_amount(in);
    package_.delivery_ticks = in.u32();
    return in.ok();
}

bool read_requisitions(ByteReader& in, RequisitionState& state) {
    state.orders.clear();
    state.next_order_id = in.u32();
    const uint32_t count = in.u32();
    if (!plausible(in, count, 41)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        RequisitionOrder order{};
        order.order_id = in.u32();
        order.unit_type = static_cast<UnitType>(in.u8());
        if (!get_enum(in, order.faction_id, kFactionValues)) return false;
        order.destination_x = get_fixed(in); order.destination_y = get_fixed(in);
        order.destination_entity_id = in.u32();
        order.produced_unit_id = in.u32();
        order.tick_ordered = in.u32();
        order.tick_estimated_completion = in.u32();
        order.in_progress = in.boolean();
        order.completed = in.boolean();
        order.cancelled = in.boolean();
        state.orders.push_back(order);
    }
    return in.ok();
}

bool RoadNetwork::read(ByteReader& in) {
    segments_.clear();
    next_id_ = in.u32();
    const uint32_t count = in.u32();
    if (!plausible(in, count, 62)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        RoadSegment segment;
        segment.id = in.u32();
        segment.engineer = in.u32();
        if (!get_enum(in, segment.owner, kFactionValues)) return false;
        segment.start_x = Fixed::from_raw(in.i64()); segment.start_y = Fixed::from_raw(in.i64());
        segment.end_x = Fixed::from_raw(in.i64()); segment.end_y = Fixed::from_raw(in.i64());
        segment.width = Fixed::from_raw(in.i64());
        segment.done_ticks = in.u32();
        segment.total_ticks = in.u32();
        if (segment.done_ticks > segment.total_ticks) return false;
        if (!get_ids(in, segment.connected_segments)) return false;
        segment.completed = in.boolean();
        // Finishing a road walks it in half cells and widens it by its width, so its numbers are held
        // to what the game lays: ends on the largest map, no longer than the data lets an order be
        // (a public road is shorter), and no wider than the road data may say.
        const Fixed edge = Fixed::from_int(int64_t{kLargestTheaterKm} * 1000);
        for (const Fixed end : {segment.start_x, segment.start_y, segment.end_x, segment.end_y}) {
            if (end < -edge || end > edge) return false;
        }
        if (!motion::within(segment.end_x - segment.start_x, segment.end_y - segment.start_y, Fixed::from_int(100000)) ||
            segment.width < Fixed::zero() || segment.width > Fixed::from_int(1000)) return false;
        // A road is finished by the tick that does the last of its work. One unfinished with all of it
        // done would be counted past its total, and the match could not be saved again.
        if (!segment.completed && segment.total_ticks != 0 && segment.done_ticks >= segment.total_ticks) return false;
        segments_.push_back(std::move(segment));
    }
    return in.ok();
}

bool Terrain::read(ByteReader& in) {
    heights_.clear();
    world_width_ = Fixed::from_raw(in.i64());
    world_height_ = Fixed::from_raw(in.i64());
    revision_ = in.u32();
    const uint32_t count = in.u32();
    if (!plausible(in, count, 8)) return false;
    heights_.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        heights_.push_back(Fixed::from_raw(in.i64()));
        if (!VisionMap::is_a_height(heights_.back())) return false;   // sight lines are drawn over it
    }
    return in.ok();
}

void write_unit_groups(ByteWriter& out, const GroupTable& groups) {
    out.u32(static_cast<uint32_t>(groups.size()));
    for (const auto& [unit, group] : groups) {   // ascending id
        out.u32(unit);
        out.u32(group);
    }
}

bool read_unit_groups(ByteReader& in, GroupTable& groups) {
    groups.clear();
    const uint32_t units = in.u32();
    if (!plausible(in, units, 8)) return false;
    for (uint32_t i = 0; i < units; ++i) {
        const EntityId unit = in.u32();
        const EntityId group = in.u32();
        // A group is named by its lowest member, so never by a later id than one of its own.
        if (unit >= kMostEntityIds || group > unit) return false;
        if (!groups.empty() && unit <= groups.rbegin()->first) return false;   // ascending, once each
        groups.emplace_hint(groups.end(), unit, group);
    }
    return in.ok();
}

bool read_territory(ByteReader& in, TerritoryState& state, CapabilityTable& unit_capabilities) {
    state.installations.clear();
    unit_capabilities.clear();
    state.zones.clear();
    const uint32_t installations = in.u32();
    if (!plausible(in, installations, 39)) return false;
    for (uint32_t i = 0; i < installations; ++i) {
        InstallationData item{};
        item.x = get_fixed(in); item.y = get_fixed(in);
        if (!get_enum(in, item.type, 7) || !get_enum(in, item.faction, kFactionValues)) return false;
        item.built_tick = in.u32();
        item.constructing = in.boolean();
        item.construction_ticks = in.u32();
        item.construction_cost = get_amount(in);
        item.construction_started_tick = in.u32();
        state.installations.push_back(item);
    }
    const uint32_t units = in.u32();
    if (!plausible(in, units, 8)) return false;
    for (uint32_t i = 0; i < units; ++i) {
        const EntityId unit = in.u32();
        if (unit >= kMostEntityIds) return false;   // tables of components are indexed by id
        const uint32_t capability_count = in.u32();
        if (!plausible(in, capability_count, 1)) return false;
        std::vector<SeizureCapability> capabilities;
        for (uint32_t k = 0; k < capability_count; ++k) {
            SeizureCapability capability{};
            if (!get_enum(in, capability, 8)) return false;   // RECON .. HARVEST_SECURED
            capabilities.push_back(capability);
        }
        if (!unit_capabilities.emplace(unit, std::move(capabilities)).second) return false;
    }
    const uint32_t zones = in.u32();
    if (!plausible(in, zones, 55)) return false;
    for (uint32_t i = 0; i < zones; ++i) {
        ZoneData zone{};
        zone.center_x = get_fixed(in); zone.center_y = get_fixed(in);
        zone.radius = get_fixed(in);
        if (!get_enum(in, zone.type, 8) || !get_enum(in, zone.state, 6) ||
            !get_enum(in, zone.controlling_faction, kFactionValues)) return false;
        zone.entry_tick = in.u32();
        zone.last_update_tick = in.u32();
        zone.security_score = get_fixed(in);
        zone.progress_value = get_fixed(in);
        zone.state_entry_tick = in.u32();
        if (!get_ids(in, zone.assigned_units)) return false;
        state.zones.push_back(std::move(zone));
    }
    return in.ok();
}

void place_logistics_tables(ComponentManager& components, LogisticsTables&& tables) {
    // What is read replaces what was there.
    for (const EntityId id : components.view<FlightDeckOperations>()) components.remove_component<FlightDeckOperations>(id);
    for (const EntityId id : components.view<SafeReturnCacheEntry>()) components.remove_component<SafeReturnCacheEntry>(id);
    for (const auto& [id, operations] : tables.flight_decks) components.add_component(id, operations);
    for (const auto& [id, entry] : tables.safe_returns) components.add_component(id, entry);
}

bool read_logistics(ByteReader& in, LogisticsState& state, LogisticsTables& tables) {
    tables = LogisticsTables{};
    state.recovery_facilities_by_type.clear();
    state.intelligence_memory.clear();
    state.facility_lookup_cache.clear();
    state.safe_return_cache_hits = state.safe_return_cache_misses = 0;
    state.facility_lookup_cache_hits = state.facility_lookup_cache_misses = 0;
    const auto get_queue = [&in](std::deque<EntityId>& queue) {
        queue.clear();
        const uint32_t size = in.u32();
        if (!plausible(in, size, 4)) return false;
        for (uint32_t i = 0; i < size; ++i) queue.push_back(in.u32());
        return in.ok();
    };
    const uint32_t decks = in.u32();
    if (!plausible(in, decks, 24)) return false;
    for (uint32_t i = 0; i < decks; ++i) {
        const EntityId facility = in.u32();
        if (facility >= kMostEntityIds) return false;
        FlightDeckOperations operations;
        if (!get_queue(operations.takeoff_queue) || !get_queue(operations.landing_queue)) return false;
        const uint32_t active = in.u32();
        if (!plausible(in, active, 9)) return false;
        for (uint32_t k = 0; k < active; ++k) {
            RunwayOperation operation;
            operation.aircraft_id = in.u32();
            if (!get_enum(in, operation.type, 2)) return false;
            operation.remaining_ticks = in.u32();
            operations.active.push_back(operation);
        }
        if (!get_ids(in, operations.recovering) || !get_ids(in, operations.stored_aircraft)) return false;
        if (!tables.flight_decks.emplace(facility, std::move(operations)).second) return false;
    }
    const uint32_t types = in.u32();
    if (!plausible(in, types, 8)) return false;
    for (uint32_t i = 0; i < types; ++i) {
        const int32_t raw = in.i32();
        if (raw < 0 || raw > 2) return false;
        std::vector<EntityId> facilities;
        if (!get_ids(in, facilities)) return false;
        if (!state.recovery_facilities_by_type.emplace(static_cast<RecoveryFacility::Type>(raw), std::move(facilities)).second) return false;
    }
    const uint32_t memories = in.u32();
    if (!plausible(in, memories, 37)) return false;
    for (uint32_t i = 0; i < memories; ++i) {
        const EntityId key = in.u32();
        Intelligence intel{};
        intel.entity_id = in.u32();
        intel.last_x = get_fixed(in); intel.last_y = get_fixed(in);
        intel.last_seen_tick = in.u32();
        intel.fresh_ticks_left = in.u32();
        if (intel.fresh_ticks_left > Intelligence::kFreshTicks) return false;
        if (!intel.restore_confidence(static_cast<uint32_t>(in.i32()))) return false;
        intel.currently_observed = in.boolean();
        if (!in.ok() || !state.intelligence_memory.emplace(key, intel).second) return false;
    }
    state.facility_revision = in.u64();
    state.crashed_aircraft_count = static_cast<size_t>(in.u64());
    state.stranded_naval_count = static_cast<size_t>(in.u64());
    const uint32_t lookups = in.u32();
    if (!plausible(in, lookups, 53)) return false;
    for (uint32_t i = 0; i < lookups; ++i) {
        FacilityLookupKey key;
        key.x = in.i32(); key.y = in.i32();
        const int32_t type = in.i32();
        if (type < 0 || type > 2) return false;
        key.type = static_cast<RecoveryFacility::Type>(type);
        key.faction = in.i32();
        FacilityLookupCacheEntry entry;
        entry.facility_id = in.u32();
        entry.facility_revision = in.u64();
        entry.origin_x = get_fixed(in); entry.origin_y = get_fixed(in);
        entry.stable_radius = state_io::get_optional_fixed(in);
        if (!in.ok() || !state.facility_lookup_cache.emplace(key, entry).second) return false;
    }
    const uint32_t returns = in.u32();
    if (!plausible(in, returns, 107)) return false;
    for (uint32_t i = 0; i < returns; ++i) {
        const EntityId id = in.u32();
        if (id >= kMostEntityIds) return false;
        SafeReturnCacheEntry entry;
        entry.x = get_fixed(in); entry.y = get_fixed(in);
        entry.facility_x = get_fixed(in); entry.facility_y = get_fixed(in);
        entry.cruise_speed = get_fixed(in);
        entry.energy_rate = get_amount(in); entry.material_rate = get_amount(in);
        entry.facility_revision = in.u64();
        entry.estimate.facility_id = in.u32();
        entry.estimate.distance = state_io::get_optional_fixed(in);
        entry.estimate.energy_cost = get_amount(in);
        entry.estimate.material_cost = get_amount(in);
        entry.estimate.flight_time_ms = state_io::get_optional_fixed(in);
        entry.estimate.safe = in.boolean();
        if (!in.ok() || !tables.safe_returns.emplace(id, entry).second) return false;
    }
    return in.ok();
}

bool Pathfinding::read(ByteReader& in) {
    const int32_t width = in.i32();
    const int32_t height = in.i32();
    const Fixed cell_size = Fixed::from_raw(in.i64());
    const Fixed origin_x = Fixed::from_raw(in.i64());
    const Fixed origin_y = Fixed::from_raw(in.i64());
    const uint32_t cells = in.u32();
    // A grid is at most a few hundred cells a side; refuse a header that cannot be one.
    if (!in.ok() || width <= 0 || height <= 0 || width > 4096 || height > 4096 ||
        static_cast<uint64_t>(width) * static_cast<uint64_t>(height) != cells ||
        cell_size < Fixed::one() || !plausible(in, (static_cast<uint64_t>(cells) + 7) / 8, 1)) return false;
    std::vector<bool> walkable(cells);
    uint8_t packed = 0;
    for (uint32_t i = 0; i < cells; ++i) {
        if (i % 8 == 0) packed = in.u8();
        walkable[i] = ((static_cast<uint32_t>(packed) >> (i % 8)) & 1u) != 0;
    }
    const uint32_t cost_count = in.u32();
    // One cost for every cell, as every grid has, each one the setter could have given. A way is
    // added up from these: with one below zero the search for it never ends.
    if (!plausible(in, cost_count, 8) || cost_count != cells) return false;
    decltype(traversal_costs_) costs;
    costs.reserve(cost_count);
    for (uint32_t i = 0; i < cost_count; ++i) {
        costs.push_back(Fixed::from_raw(in.i64()));
        if (costs.back() < least_traversal_cost() || costs.back() > most_traversal_cost()) return false;
    }
    if (!in.ok()) return false;
    grid_width_ = width;
    grid_height_ = height;
    cell_size_ = cell_size;
    origin_x_ = origin_x;
    origin_y_ = origin_y;
    walkable_ = std::move(walkable);
    traversal_costs_ = std::move(costs);
    clear_cache();  // the flow-field cache is a pure function of the grid
    return true;
}

bool SpatialGrid::read(ByteReader& in) {
    clear();
    cell_size_ = Fixed::from_raw(in.i64());
    if (!in.ok() || !(cell_size_ > Fixed::zero())) return false;
    bucket_raw_ = bucket_raw_for(cell_size_);
    const uint32_t cells = in.u32();
    if (!plausible(in, cells, 20)) return false;
    std::vector<std::pair<EntityId, CellKey>> members_seen;
    std::map<CellKey, bool> saved_cells;
    for (uint32_t i = 0; i < cells; ++i) {
        const int64_t x = in.i64();
        const int64_t y = in.i64();
        std::vector<EntityId> members;
        // write() never lists an empty cell.
        if (!get_ids(in, members) || members.empty()) return false;
        const CellKey key{x, y};
        for (const EntityId id : members) members_seen.emplace_back(id, key);
        if (!saved_cells.emplace(key, true).second) return false;
    }
    const uint32_t positions = in.u32();
    if (!plausible(in, positions, 20)) return false;
    // A saved id is untrusted: refuse one that would make the id-indexed table absurdly large.
    for (uint32_t i = 0; i < positions; ++i) {
        const EntityId id = in.u32();
        const Fixed x = Fixed::from_raw(in.i64());
        const Fixed y = Fixed::from_raw(in.i64());
        if (!in.ok() || id >= kMostEntityIds) return false;
        if (id >= slots_.size()) slots_.resize(static_cast<size_t>(id) + 1);
        if (slots_[id].present) return false;
        slots_[id].present = true;
        slots_[id].x = x;
        slots_[id].y = y;
        ++count_;
    }
    // Every unit sits in exactly one cell, the cell its position says, and every cell member has a position.
    if (members_seen.size() != count_) return false;
    std::vector<char> placed(slots_.size(), 0);
    for (const auto& [id, key] : members_seen) {
        if (id >= slots_.size() || !slots_[id].present || placed[id]) return false;
        if (key != cell_key(slots_[id].x, slots_[id].y)) return false;
        placed[id] = 1;
    }
    // The buckets, filled in ascending id.
    for (size_t id = 0; id < slots_.size(); ++id) {
        Slot& slot = slots_[id];
        if (!slot.present) continue;
        slot.cell = bucket_key(slot.x, slot.y);
        grid_[slot.cell].push_back(static_cast<EntityId>(id));
    }
    return in.ok();
}

bool VisionMap::read(ByteReader& in) {
    const int32_t width = in.i32();
    const int32_t height = in.i32();
    // The Simulation has configured this map for the world's size before reading into it.
    if (!in.ok() || width != width_ || height != height_) return false;
    for (auto* group : {&cells_, &sky_}) {
        for (auto& cells : *group) {
            const uint32_t count = in.u32();
            if (!plausible(in, count, 1) || count != cells.size()) return false;
            for (uint8_t& cell : cells) cell = in.u8();
        }
    }
    return in.ok();
}

void VisionMap::write_heights(ByteWriter& out) const {
    out.u32(static_cast<uint32_t>(heights_.size()));
    for (const Fixed height : heights_) out.i64(height.raw());
}

bool VisionMap::read_heights(ByteReader& in) {
    const uint32_t count = in.u32();
    if (!plausible(in, count, 8) || count != heights_.size()) return false;
    for (Fixed& height : heights_) {
        height = Fixed::from_raw(in.i64());
        if (!is_a_height(height)) return false;
    }
    return in.ok();
}

}  // namespace rts
