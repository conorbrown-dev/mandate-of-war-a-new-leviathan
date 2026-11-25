// The whole simulation as bytes, and a hash of those bytes.
//
// Every piece of state that decides what happens next is written here, field by
// field, little-endian, tables in ascending id order. What is deliberately left
// out is listed at the bottom of write_full_state() with the reason, so a
// reader can tell "not state" from "forgotten".
#include "simulation/simulation.hpp"

#include "mow/sim/hash.hpp"
#include "simulation/component_state.hpp"
#include "util/state_io.hpp"

namespace rts {

namespace {

using mow::sim::ByteWriter;
using state_io::put_f32;

void put_input_command(ByteWriter& out, const InputCommand& command) {
    out.u32(command.tick_id);
    out.u32(command.entity_id);
    out.u8(command.player_id);
    out.u8(command.cmd_type);
    out.u16(static_cast<uint16_t>(command.target_x));
    out.u16(static_cast<uint16_t>(command.target_y));
    out.u32(command.extra);
}

void put_commands(ByteWriter& out, const std::vector<InputCommand>& commands) {
    out.u32(static_cast<uint32_t>(commands.size()));
    for (const InputCommand& command : commands) put_input_command(out, command);
}

template<typename T, size_t N>
void put_int_array(ByteWriter& out, const std::array<T, N>& values) {
    for (const T value : values) out.i32(static_cast<int32_t>(value));
}

}  // namespace

void Simulation::write_full_state(ByteWriter& out) const {
    // Clock and switches.
    out.u32(tick_);
    out.boolean(running_);
    out.boolean(ai_enabled_);
    out.boolean(intelligence_tracking_);
    out.u8(static_cast<uint8_t>(intelligence_observer_));
    put_f32(out, game_speed_);
    put_f32(out, elapsed_ms_);
    put_f32(out, last_tick_ms_);
    put_f32(out, command_position_scale_);
    out.boolean(theater_water_rules_enabled_);
    put_f32(out, world_width_);
    put_f32(out, world_height_);

    // Who exists and what they are worth.
    entity_manager_.write(out);
    put_int_array(out, unit_counts_);
    out.i32(unit_cap_per_player_);

    // Orders in and out.
    put_commands(out, command_log_);
    put_commands(out, playback_);
    out.u64(playback_cursor_);
    put_commands(out, command_manager_.get_local_commands());

    // The match and how it ends.
    out.u32(match_player_post_);
    out.u32(match_enemy_post_);
    out.i32(match_result_);
    out.i32(match_victory_reason_);
    out.u8(static_cast<uint8_t>(match_player_faction_));
    out.u8(static_cast<uint8_t>(match_enemy_faction_));
    out.u32(match_start_tick_);
    state_io::put_ids(out, key_site_victory_sites_);
    out.i32(key_sites_required_);
    out.u32(key_site_hold_ticks_required_);
    put_int_array(out, key_sites_held_);
    for (const uint32_t ticks : key_site_hold_ticks_) out.u32(ticks);

    // Ground sites and supply.
    out.u32(static_cast<uint32_t>(site_claims_.size()));
    for (const SiteClaim& claim : site_claims_) {
        put_f32(out, claim.x); put_f32(out, claim.y);
        put_f32(out, claim.half_x); put_f32(out, claim.half_y);
        put_f32(out, claim.pad_height);
    }
    out.u32(static_cast<uint32_t>(fuel_captures_.size()));
    for (const FuelCapture& capture : fuel_captures_) {
        out.u32(capture.unit);
        out.u32(capture.depot);
    }
    out.u32(static_cast<uint32_t>(site_captures_.size()));
    for (const SiteCapture& capture : site_captures_) {
        out.u32(capture.unit);
        out.u32(capture.node);
        out.u32(capture.extractor);
    }
    out.u32(static_cast<uint32_t>(fuel_shipments_.size()));
    for (const FuelShipment& shipment : fuel_shipments_) {
        out.u8(static_cast<uint8_t>(shipment.faction));
        put_f32(out, shipment.x); put_f32(out, shipment.y);
        put_f32(out, shipment.remaining_ms);
        out.u32(shipment.transport);
        put_f32(out, shipment.total_ms);
        out.u32(shipment.port_id);
    }
    out.boolean(ground_fuel_burn_);
    put_int_array(out, fuel_starved_);

    // Power work orders.
    out.u32(static_cast<uint32_t>(power_tasks_.size()));
    for (const PowerTask& task : power_tasks_) {
        out.u32(task.unit);
        out.u8(static_cast<uint8_t>(task.order));
        out.u32(task.target);
        put_f32(out, task.x); put_f32(out, task.y);
    }

    // Forces arriving by transport.
    out.boolean(forces_by_transport_);
    for (size_t faction = 0; faction < FACTION_COUNT; ++faction) {
        out.boolean(has_landing_zone_[faction]);
        put_f32(out, landing_zones_[faction][0]);
        put_f32(out, landing_zones_[faction][1]);
        for (const TransportRoute& route : transport_routes_[faction]) {
            out.boolean(route.enabled);
            put_f32(out, route.entry_x); put_f32(out, route.entry_y);
            put_f32(out, route.terminal_x); put_f32(out, route.terminal_y);
        }
    }
    out.u32(static_cast<uint32_t>(inbound_forces_.size()));
    for (const InboundForce& force : inbound_forces_) {
        out.u8(static_cast<uint8_t>(force.faction));
        out.u8(static_cast<uint8_t>(force.type));
        out.u32(force.arrive_tick);
        out.boolean(force.airdrop);
        put_f32(out, force.drop_x); put_f32(out, force.drop_y);
        out.u32(force.drop_sequence);
        out.i32(force.count);
        out.i32(force.dropped);
        out.u32(force.launch_tick);
        out.u32(force.transport);
        out.boolean(force.released);
        out.u8(force.route_mode);
        out.u32(force.order_id);
        out.u32(force.port_id);
        out.boolean(force.naval_build);
    }
    out.u32(next_transport_order_id_);
    out.u32(paradrop_sequence_);
    put_int_array(out, ships_lost_);
    put_int_array(out, paradrops_lost_);

    // What the layout generator made.
    out.u32(layout_.villages_generated);
    out.u32(layout_.roads_built);
    out.u32(layout_.feeders_built);
    state_io::put_ids(out, layout_.feeder_ids);
    out.boolean(world_summary_.built);
    for (size_t side = 0; side < 2; ++side) {
        out.i32(world_summary_.faction[side]);
        out.u32(world_summary_.base[side]);
        out.u32(world_summary_.engineer[side]);
    }
    out.boolean(delivery_rule_.enabled);
    out.i32(delivery_rule_.faction);
    put_f32(out, delivery_rule_.radius);
    out.u32(static_cast<uint32_t>(layout_.buildings.size()));
    for (const GeneratedBuilding& building : layout_.buildings) {
        put_f32(out, building.x); put_f32(out, building.y);
        out.u8(building.type);
        out.u16(building.scale_permille);
        out.u16(building.yaw_turns);
    }

    // Managers whose state lives in their own resources.
    write_production_state(out, production_manager_.state());
    write_combat_state(out, combat_manager_.state());
    write_projectile_state(out, combat_manager_.projectile_manager().state());
    write_ai_state(out, ai_manager_->state());
    write_order_state(out, orders_);

    // World and infrastructure.
    terrain_.write(out);
    road_network_.write(out);
    power_grid_.write(out);
    port_network_.write(out);
    territorial_control_.write(out);
    control_point_battle_.write(out);
    reinforcement_delivery_.write(out);
    requisition_manager_.write(out);
    logistics_manager_.write(out);

    // Movement grids and the spatial index.
    pathfinding_.write(out);
    naval_pathfinding_.write(out);
    air_pathfinding_.write(out);
    spatial_grid_.write(out);

    // What each side has seen. Sightings are the shared memory the player's map
    // and the AI both read; the vision maps are refreshed every few ticks, so
    // between refreshes they are state, not something to recompute.
    out.boolean(vision_active_);
    out.u32(vision_revision_);
    out.u32(vision_terrain_revision_);
    vision_map_.write(out);
    intel_map_.write(out);
    for (const SightingLog& log : sightings_) {
        out.u32(static_cast<uint32_t>(log.size()));
        for (const auto& [id, sighting] : log) {
            out.u32(id);
            put_f32(out, sighting.x); put_f32(out, sighting.y);
            out.i32(sighting.unit_type);
            out.u32(sighting.tick);
            out.boolean(sighting.mobile);
            out.boolean(sighting.in_view);
        }
    }

    // What every entity is made of: all component data, in ascending entity id.
    write_components(out, component_manager_);

    // Not written, and why:
    //  - presentation only, never read by a rule: combat_events_, radio_events_
    //    and their sequence numbers, air_threats_ (it only triggers a radio
    //    call), fuel_supply_reasons_ and power_notices_ (HUD text).
    //  - the output record of the match, not an input to it: match_record_.
    //  - rebuilt on every use from the state above: contact_grid_,
    //    combat_observers_, radar_contacts_, vision_sources_.
    //  - what the sub-managers leave out is listed in manager_state.cpp.
    //  - still to come: the readers for saves (S13).
}

uint64_t Simulation::full_state_hash() const {
    ByteWriter bytes;
    write_full_state(bytes);
    mow::sim::Fnv1a64 hash;
    hash.bytes(bytes.data());
    return hash.digest();
}

}  // namespace rts
