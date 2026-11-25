// State writers for the managers that own their own tables: power, ports,
// control points, reinforcement, requisition, roads, terrain, territory,
// logistics, pathfinding grids, the spatial index and the vision maps.
//
// Each writes every field that can change what happens next, field by field,
// little-endian, tables in ascending key order. They are members of their
// classes (the fields are private) defined here so one file shows the whole
// picture. Readers for save files arrive with S13.
//
// Not written, and why:
//  - Pathfinding flow-field cache: a pure function of the walkable grid and
//    costs, regenerated on demand; eviction never changes a result.
//  - LogisticsManager hit and miss counters: diagnostics.
//  - VisionMap terrain heights: resampled from Terrain whenever its revision
//    changes. The visible cells ARE written: they are only refreshed every
//    few ticks, so between refreshes they decide what units may target.
#include <algorithm>
#include <vector>

#include "ecs/components/territorial_control.hpp"
#include "logistics/logistics.hpp"
#include "mow/sim/bytes.hpp"
#include "pathfinding/pathfinding.hpp"
#include "production/requisition_manager.hpp"
#include "simulation/control_point_battle.hpp"
#include "simulation/ports.hpp"
#include "simulation/power_grid.hpp"
#include "simulation/reinforcement_delivery.hpp"
#include "simulation/road_network.hpp"
#include "simulation/terrain.hpp"
#include "simulation/vision_map.hpp"
#include "spatial/spatial_grid.hpp"
#include "util/state_io.hpp"

namespace rts {

namespace {
using mow::sim::ByteWriter;
using state_io::put_f32;
using state_io::put_string;
}  // namespace

void PowerGrid::write(ByteWriter& out) const {
    out.u32(static_cast<uint32_t>(nodes_.size()));
    for (const auto& [id, node] : nodes_) {
        out.u32(id);
        out.u32(node.id);
        out.u8(static_cast<uint8_t>(node.kind));
        put_f32(out, node.x); put_f32(out, node.y);
        out.i32(node.owner);
        put_f32(out, node.output_mw); put_f32(out, node.demand_mw);
    }
    out.u32(static_cast<uint32_t>(lines_.size()));
    for (const auto& [id, line] : lines_) {
        out.u32(id);
        out.u32(line.id); out.u32(line.from); out.u32(line.to);
        out.u8(static_cast<uint8_t>(line.kind));
        out.i32(line.owner);
        out.boolean(line.intact);
        out.u32(static_cast<uint32_t>(line.path.size()));
        for (const auto& point : line.path) { put_f32(out, point[0]); put_f32(out, point[1]); }
        put_f32(out, line.length);
        put_f32(out, line.cut_x); put_f32(out, line.cut_y);
        put_f32(out, line.repair_remaining_ms);
        out.i32(line.repair_faction);
    }
    for (const float demand : structure_demand_) put_f32(out, demand);
}

void PortNetwork::write(ByteWriter& out) const {
    out.u32(static_cast<uint32_t>(ports_.size()));
    for (const auto& [id, port] : ports_) {
        out.u32(id);
        out.u32(port.id);
        put_f32(out, port.x); put_f32(out, port.y);
        put_f32(out, port.berth_x); put_f32(out, port.berth_y);
        put_f32(out, port.entry_x); put_f32(out, port.entry_y);
        out.i32(port.owner);
        out.i32(port.claimant);
        put_f32(out, port.hold_ms);
        put_f32(out, port.hp);
        out.boolean(port.destroyed);
        out.u32(port.entity);
    }
}

void ControlPointBattle::write(ByteWriter& out) const {
    out.u8(static_cast<uint8_t>(player_));
    out.u8(static_cast<uint8_t>(enemy_));
    out.u8(static_cast<uint8_t>(result_));
    put_f32(out, hold_elapsed_ms_);
    put_f32(out, hold_duration_ms_);
    out.boolean(player_has_held_all_points_);
    out.u32(static_cast<uint32_t>(points_.size()));
    for (const ControlPointSnapshot& point : points_) {
        put_f32(out, point.definition.x); put_f32(out, point.definition.y);
        put_f32(out, point.definition.radius);
        out.u8(static_cast<uint8_t>(point.state));
        put_f32(out, point.capture_progress);
        out.u32(point.friendly_units);
        out.u32(point.enemy_units);
    }
}

void ReinforcementDelivery::write(ByteWriter& out) const {
    out.u8(static_cast<uint8_t>(state_));
    out.u8(static_cast<uint8_t>(owner_));
    put_f32(out, zone_x_); put_f32(out, zone_y_); put_f32(out, zone_radius_);
    put_f32(out, selected_x_); put_f32(out, selected_y_);
    put_f32(out, elapsed_ms_);
    out.boolean(delivery_completed_);
    put_string(out, reason_);
    out.u8(static_cast<uint8_t>(package_.unit_type));
    put_f32(out, package_.material_cost);
    put_f32(out, package_.delivery_duration_ms);
}

void RequisitionManager::write(ByteWriter& out) const {
    out.u32(next_order_id_);
    out.u32(static_cast<uint32_t>(orders_.size()));
    for (const RequisitionOrder& order : orders_) {  // order of request is the state
        out.u32(order.order_id);
        out.u8(static_cast<uint8_t>(order.unit_type));
        out.u8(static_cast<uint8_t>(order.faction_id));
        put_f32(out, order.destination_x); put_f32(out, order.destination_y);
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
        put_f32(out, segment.start_x); put_f32(out, segment.start_y);
        put_f32(out, segment.end_x); put_f32(out, segment.end_y);
        put_f32(out, segment.width);
        put_f32(out, segment.build_progress);
        put_f32(out, segment.build_time_seconds);
        state_io::put_ids(out, segment.connected_segments);
        out.boolean(segment.completed);
    }
}

void Terrain::write(ByteWriter& out) const {
    put_f32(out, world_width_);
    put_f32(out, world_height_);
    out.u32(revision_);
    out.u32(static_cast<uint32_t>(heights_.size()));
    for (const float height : heights_) put_f32(out, height);
}

void TerritorialControlManager::write(ByteWriter& out) const {
    out.u32(static_cast<uint32_t>(installations_.size()));
    for (const InstallationData& item : installations_) {
        put_f32(out, item.x); put_f32(out, item.y);
        out.u8(static_cast<uint8_t>(item.type));
        out.u8(static_cast<uint8_t>(item.faction));
        out.u32(item.built_tick);
        out.boolean(item.constructing);
        put_f32(out, item.construction_progress);
        put_f32(out, item.construction_cost);
        out.u32(item.construction_started_tick);
    }
    // An unordered map: written in ascending id so the bytes do not depend on
    // the standard library's bucket order.
    std::vector<EntityId> units;
    units.reserve(unit_capabilities_.size());
    for (const auto& entry : unit_capabilities_) units.push_back(entry.first);
    std::sort(units.begin(), units.end());
    out.u32(static_cast<uint32_t>(units.size()));
    for (const EntityId unit : units) {
        out.u32(unit);
        const auto& capabilities = unit_capabilities_.at(unit);
        out.u32(static_cast<uint32_t>(capabilities.size()));
        for (const SeizureCapability capability : capabilities) out.u8(static_cast<uint8_t>(capability));
    }
    out.u32(static_cast<uint32_t>(zones_.size()));
    for (const ZoneData& zone : zones_) {
        put_f32(out, zone.center_x); put_f32(out, zone.center_y);
        put_f32(out, zone.radius);
        out.u8(static_cast<uint8_t>(zone.type));
        out.u8(static_cast<uint8_t>(zone.state));
        out.u8(static_cast<uint8_t>(zone.controlling_faction));
        out.u32(zone.entry_tick);
        out.u32(zone.last_update_tick);
        put_f32(out, zone.security_score);
        put_f32(out, zone.progress_value);
        out.u32(zone.state_entry_tick);
        state_io::put_ids(out, zone.assigned_units);
    }
}

void LogisticsManager::write(ByteWriter& out) const {
    const auto put_queue = [&out](const std::deque<EntityId>& queue) {
        out.u32(static_cast<uint32_t>(queue.size()));
        for (const EntityId id : queue) out.u32(id);
    };
    out.u32(static_cast<uint32_t>(flight_deck_operations_.size()));
    for (const auto& [facility, operations] : flight_deck_operations_) {
        out.u32(facility);
        put_queue(operations.takeoff_queue);
        put_queue(operations.landing_queue);
        out.u32(static_cast<uint32_t>(operations.active.size()));
        for (const RunwayOperation& operation : operations.active) {
            out.u32(operation.aircraft_id);
            out.u8(static_cast<uint8_t>(operation.type));
            put_f32(out, operation.remaining_ms);
        }
        state_io::put_ids(out, operations.recovering);
        state_io::put_ids(out, operations.stored_aircraft);
    }
    out.u32(static_cast<uint32_t>(recovery_facilities_by_type_.size()));
    for (const auto& [type, facilities] : recovery_facilities_by_type_) {
        out.i32(static_cast<int32_t>(type));
        state_io::put_ids(out, facilities);
    }
    out.u32(static_cast<uint32_t>(intelligence_memory_.size()));
    for (const auto& [id, intel] : intelligence_memory_) {
        out.u32(id);
        out.u32(intel.entity_id);
        put_f32(out, intel.last_x); put_f32(out, intel.last_y);
        out.u32(intel.last_seen_tick);
        put_f32(out, intel.freshness);
        out.i32(static_cast<int32_t>(intel.confidence));
        out.boolean(intel.currently_observed);
    }
    out.u64(facility_revision_);
    out.u64(crashed_aircraft_count_);
    out.u64(stranded_naval_count_);
    // These two caches are NOT pure memoization: an estimate is reused while
    // the aircraft stays within SAFE_RETURN_CACHE_DISTANCE, so a cold cache can
    // answer differently from a warm one. Until that is removed or made exact
    // they are state.
    out.u32(static_cast<uint32_t>(facility_lookup_cache_.size()));
    for (const auto& [key, entry] : facility_lookup_cache_) {
        out.i32(key.x); out.i32(key.y);
        out.i32(static_cast<int32_t>(key.type));
        out.i32(key.faction);
        out.u32(entry.facility_id);
        out.u64(entry.facility_revision);
        put_f32(out, entry.origin_x); put_f32(out, entry.origin_y);
        put_f32(out, entry.stable_radius);
    }
    out.u32(static_cast<uint32_t>(safe_return_cache_.size()));
    for (const auto& [id, entry] : safe_return_cache_) {
        out.u32(id);
        put_f32(out, entry.x); put_f32(out, entry.y);
        put_f32(out, entry.facility_x); put_f32(out, entry.facility_y);
        put_f32(out, entry.cruise_speed);
        put_f32(out, entry.energy_rate); put_f32(out, entry.material_rate);
        out.u64(entry.facility_revision);
        out.u32(entry.estimate.facility_id);
        put_f32(out, entry.estimate.distance);
        put_f32(out, entry.estimate.energy_cost);
        put_f32(out, entry.estimate.material_cost);
        put_f32(out, entry.estimate.flight_time_ms);
        out.boolean(entry.estimate.safe);
    }
}

void Pathfinding::write(ByteWriter& out) const {
    out.i32(grid_width_);
    out.i32(grid_height_);
    put_f32(out, cell_size_);
    put_f32(out, origin_x_);
    put_f32(out, origin_y_);
    out.u32(static_cast<uint32_t>(walkable_.size()));
    uint8_t packed = 0;
    int bits = 0;
    for (const bool cell : walkable_) {
        packed = static_cast<uint8_t>(packed | ((cell ? 1u : 0u) << bits));
        if (++bits == 8) { out.u8(packed); packed = 0; bits = 0; }
    }
    if (bits != 0) out.u8(packed);
    out.u32(static_cast<uint32_t>(traversal_costs_.size()));
    for (const float cost : traversal_costs_) put_f32(out, cost);
}

void SpatialGrid::write(ByteWriter& out) const {
    put_f32(out, cell_size_);
    // The cells sit in an unordered map. Cells go out in ascending key order and
    // the entities inside a cell in ascending id: queries return sorted ids, so
    // arrival order inside a cell is history and not part of the state.
    std::vector<CellKey> keys;
    keys.reserve(grid_.size());
    for (const auto& entry : grid_) keys.push_back(entry.first);
    std::sort(keys.begin(), keys.end());
    out.u32(static_cast<uint32_t>(keys.size()));
    for (const CellKey& key : keys) {
        out.i32(key.first);
        out.i32(key.second);
        std::vector<EntityId> members = grid_.at(key);
        std::sort(members.begin(), members.end());
        state_io::put_ids(out, members);
    }
    std::vector<EntityId> ids;
    ids.reserve(positions_.size());
    for (const auto& entry : positions_) ids.push_back(entry.first);
    std::sort(ids.begin(), ids.end());
    out.u32(static_cast<uint32_t>(ids.size()));
    for (const EntityId id : ids) {
        const Position& position = positions_.at(id);
        out.u32(id);
        put_f32(out, position.x); put_f32(out, position.y); put_f32(out, position.z);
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

}  // namespace rts
