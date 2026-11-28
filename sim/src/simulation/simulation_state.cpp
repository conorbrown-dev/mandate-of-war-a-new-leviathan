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
using state_io::put_fixed;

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
    out.i32(command_position_scale_);
    out.boolean(theater_water_rules_enabled_);
    put_fixed(out, world_width_);
    put_fixed(out, world_height_);

    // Who exists and what they are worth.
    entity_manager_.write(out);
    put_int_array(out, unit_counts_);
    out.i32(unit_cap_per_player());

    // Orders in and out.
    put_commands(out, command_log_);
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
        put_fixed(out, claim.x); put_fixed(out, claim.y);
        put_fixed(out, claim.half_x); put_fixed(out, claim.half_y);
        put_fixed(out, claim.pad_height);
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
        put_fixed(out, shipment.x); put_fixed(out, shipment.y);
        out.u32(shipment.remaining_ticks);
        out.u32(shipment.transport);
        out.u32(shipment.total_ticks);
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
        put_fixed(out, task.x); put_fixed(out, task.y);
    }

    // Forces arriving by transport.
    out.boolean(forces_by_transport_);
    for (size_t faction = 0; faction < FACTION_COUNT; ++faction) {
        out.boolean(has_landing_zone_[faction]);
        put_fixed(out, landing_zones_[faction][0]);
        put_fixed(out, landing_zones_[faction][1]);
        for (const TransportRoute& route : transport_routes_[faction]) {
            out.boolean(route.enabled);
            put_fixed(out, route.entry_x); put_fixed(out, route.entry_y);
            put_fixed(out, route.terminal_x); put_fixed(out, route.terminal_y);
        }
    }
    out.u32(static_cast<uint32_t>(inbound_forces_.size()));
    for (const InboundForce& force : inbound_forces_) {
        out.u8(static_cast<uint8_t>(force.faction));
        out.u8(static_cast<uint8_t>(force.type));
        out.u32(force.arrive_tick);
        out.boolean(force.airdrop);
        put_fixed(out, force.drop_x); put_fixed(out, force.drop_y);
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
    put_fixed(out, delivery_rule_.radius);
    out.u32(static_cast<uint32_t>(layout_.buildings.size()));
    for (const GeneratedBuilding& building : layout_.buildings) {
        put_fixed(out, building.x); put_fixed(out, building.y);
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
            put_fixed(out, sighting.x); put_fixed(out, sighting.y);
            out.i32(sighting.unit_type);
            out.u32(sighting.tick);
            out.boolean(sighting.mobile);
            out.boolean(sighting.in_view);
        }
    }

    // Sources of sight that outlast a refresh (command posts and finished structures), and the two
    // grids that are only refreshed every few ticks, so between refreshes they are state.
    out.u32(static_cast<uint32_t>(vision_sources_.size()));
    for (const VisionSource& source : vision_sources_) {
        out.u8(static_cast<uint8_t>(source.faction));
        put_fixed(out, source.x); put_fixed(out, source.y);
        put_fixed(out, source.radius); put_fixed(out, source.eye_height);
    }
    for (const uint8_t cell : contact_grid_) out.u8(cell);
    for (const auto& contacts : radar_contacts_) {
        out.u32(static_cast<uint32_t>(contacts.size()));
        for (const auto& contact : contacts) { put_fixed(out, contact[0]); put_fixed(out, contact[1]); }
    }
    // The vision maps hold terrain heights sampled at some revision. They are a function of the
    // terrain, except in the few ticks after the terrain changed and before the next refresh,
    // when they are older than it. Only then are they written.
    const bool stale_vision_heights = vision_active_ && vision_terrain_revision_ != terrain_.revision();
    out.boolean(stale_vision_heights);
    if (stale_vision_heights) {
        vision_map_.write_heights(out);
        intel_map_.write_heights(out);
    }

    // What every entity is made of: all component data, in ascending entity id.
    write_components(out, component_manager_);

    // Not written, and why:
    //  - presentation only, never read by a rule: combat_events_, radio_events_
    //    and their sequence numbers, air_threats_ (it only triggers a radio
    //    call), fuel_supply_reasons_ and power_notices_ (HUD text).
    //  - the output record of the match, not an input to it: match_record_.
    //  - the playback script and its cursor (play_back_commands): how orders are being supplied
    //    from outside, like the network port, not the match. A replay run and the match it
    //    replays must hash alike, which they could not if the script were in the hash.
    //  - rebuilt on every use from the state above: combat_observers_.
    //  - what the sub-managers leave out is listed in manager_state.cpp.
}

// ---------------------------------------------------------------------------------------------
// The reader: exactly what write_full_state wrote, in the same order.
// ---------------------------------------------------------------------------------------------

namespace {

using mow::sim::ByteReader;
using state_io::get_fixed;
using state_io::get_ids;
using state_io::plausible;

constexpr uint8_t kFactionValues = 3;  // FactionId has three values today

bool get_faction(ByteReader& in, FactionId& faction) {
    const uint8_t raw = in.u8();
    if (raw >= kFactionValues) return false;
    faction = static_cast<FactionId>(raw);
    return in.ok();
}

bool get_commands(ByteReader& in, std::vector<InputCommand>& commands) {
    commands.clear();
    const uint32_t count = in.u32();
    if (!plausible(in, count, 16)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        InputCommand command{};
        command.tick_id = in.u32();
        command.entity_id = in.u32();
        command.player_id = in.u8();
        command.cmd_type = in.u8();
        command.target_x = static_cast<int16_t>(in.u16());
        command.target_y = static_cast<int16_t>(in.u16());
        command.extra = in.u32();
        commands.push_back(command);
    }
    return in.ok();
}

template<typename T, size_t N>
bool get_int_array(ByteReader& in, std::array<T, N>& values) {
    for (T& value : values) value = static_cast<T>(in.i32());
    return in.ok();
}

}  // namespace

bool Simulation::read_full_state(std::span<const uint8_t> bytes, std::optional<uint64_t> expected_hash) {
    {
        // A trial run in a scratch simulation, so a bad save cannot leave this one half written.
        Simulation trial;
        ByteReader reader(bytes);
        if (!trial.read_state_fields(reader)) {
            load_error_ = trial.load_error_;
            return false;
        }
        if (reader.remaining() != 0) {
            load_error_ = "bytes left over after the save";
            return false;
        }
        if (expected_hash && trial.full_state_hash() != *expected_hash) {
            load_error_ = "what was read does not hash to what was written (the reader and writer disagree)";
            return false;
        }
    }
    ByteReader reader(bytes);
    load_error_.clear();
    // The same bytes read the same way into a simulation in the same starting condition.
    return read_state_fields(reader);
}

// Reads the fields into this simulation. On failure it is left reset (start()) and partly
// filled, which is why read_full_state() only runs it on this simulation once a trial succeeded.
bool Simulation::read_state_fields(ByteReader& in) {
    const char* stage = "clock";
    const auto fail = [this, &stage]() {
        start();
        load_error_ = stage;
        return false;
    };
    start();  // a clean slate; everything below overwrites it
    load_error_.clear();

    // Clock and switches.
    tick_ = in.u32();
    running_ = in.boolean();
    ai_enabled_ = in.boolean();
    intelligence_tracking_ = in.boolean();
    if (!get_faction(in, intelligence_observer_)) return fail();
    command_position_scale_ = in.i32();
    if (command_position_scale_ != 1 && command_position_scale_ != kFineCommandScale) return fail();
    theater_water_rules_enabled_ = in.boolean();
    world_width_ = get_fixed(in);
    world_height_ = get_fixed(in);
    // The sight grids are made from these two, further down, so their size is checked before
    // anything is made from it. Zero is a theatre that was never sized.
    const Fixed widest = Fixed::from_int(int64_t{kLargestTheaterKm} * 1000);
    if (world_width_ < Fixed::zero() || world_width_ > widest || world_height_ < Fixed::zero() || world_height_ > widest) {
        return fail();
    }

    // Who exists and what they are worth.
    stage = "entities";
    if (!entity_manager_.read(in)) return fail();
    if (!get_int_array(in, unit_counts_)) return fail();
    unit_cap_override_ = in.i32();

    // Orders in and out.
    stage = "commands";
    std::vector<InputCommand> local_commands;
    if (!get_commands(in, command_log_) || !get_commands(in, local_commands)) return fail();
    command_manager_.clear();
    if (!command_manager_.inject_local_commands(local_commands)) return fail();

    // The match and how it ends.
    stage = "match";
    match_player_post_ = in.u32();
    match_enemy_post_ = in.u32();
    match_result_ = in.i32();
    match_victory_reason_ = in.i32();
    if (!get_faction(in, match_player_faction_) || !get_faction(in, match_enemy_faction_)) return fail();
    match_start_tick_ = in.u32();
    if (!get_ids(in, key_site_victory_sites_)) return fail();
    key_sites_required_ = in.i32();
    key_site_hold_ticks_required_ = in.u32();
    if (!get_int_array(in, key_sites_held_)) return fail();
    for (uint32_t& ticks : key_site_hold_ticks_) ticks = in.u32();

    // Ground sites and supply.
    stage = "sites and supply";
    const uint32_t claims = in.u32();
    if (!plausible(in, claims, 40)) return fail();
    for (uint32_t i = 0; i < claims; ++i) {
        SiteClaim claim{};
        claim.x = get_fixed(in); claim.y = get_fixed(in);
        claim.half_x = get_fixed(in); claim.half_y = get_fixed(in);
        claim.pad_height = get_fixed(in);
        if (!VisionMap::is_a_height(claim.pad_height)) return fail();   // earthworks give the ground this height
        site_claims_.push_back(claim);
    }
    const uint32_t fuel_captures = in.u32();
    if (!plausible(in, fuel_captures, 8)) return fail();
    for (uint32_t i = 0; i < fuel_captures; ++i) {
        FuelCapture capture;
        capture.unit = in.u32();
        capture.depot = in.u32();
        fuel_captures_.push_back(capture);
    }
    const uint32_t site_captures = in.u32();
    if (!plausible(in, site_captures, 12)) return fail();
    for (uint32_t i = 0; i < site_captures; ++i) {
        SiteCapture capture;
        capture.unit = in.u32();
        capture.node = in.u32();
        capture.extractor = in.u32();
        site_captures_.push_back(capture);
    }
    const uint32_t shipments = in.u32();
    if (!plausible(in, shipments, 33)) return fail();
    for (uint32_t i = 0; i < shipments; ++i) {
        FuelShipment shipment;
        if (!get_faction(in, shipment.faction)) return fail();
        shipment.x = get_fixed(in); shipment.y = get_fixed(in);
        shipment.remaining_ticks = in.u32();
        shipment.transport = in.u32();
        shipment.total_ticks = in.u32();
        shipment.port_id = in.u32();
        fuel_shipments_.push_back(shipment);
    }
    ground_fuel_burn_ = in.boolean();
    if (!get_int_array(in, fuel_starved_)) return fail();

    // Power work orders.
    stage = "power tasks";
    const uint32_t tasks = in.u32();
    if (!plausible(in, tasks, 25)) return fail();
    for (uint32_t i = 0; i < tasks; ++i) {
        PowerTask task;
        task.unit = in.u32();
        const uint8_t order = in.u8();
        if (order < 1 || order > 4) return fail();
        task.order = static_cast<PowerOrder>(order);
        task.target = in.u32();
        task.x = get_fixed(in); task.y = get_fixed(in);
        power_tasks_.push_back(task);
    }

    // Forces arriving by transport.
    stage = "transport";
    forces_by_transport_ = in.boolean();
    for (size_t faction = 0; faction < FACTION_COUNT; ++faction) {
        has_landing_zone_[faction] = in.boolean();
        landing_zones_[faction][0] = get_fixed(in);
        landing_zones_[faction][1] = get_fixed(in);
        for (TransportRoute& route : transport_routes_[faction]) {
            route.enabled = in.boolean();
            route.entry_x = get_fixed(in); route.entry_y = get_fixed(in);
            route.terminal_x = get_fixed(in); route.terminal_y = get_fixed(in);
        }
    }
    const uint32_t inbound = in.u32();
    if (!plausible(in, inbound, 54)) return fail();
    for (uint32_t i = 0; i < inbound; ++i) {
        InboundForce force;
        if (!get_faction(in, force.faction)) return fail();
        force.type = static_cast<UnitType>(in.u8());   // unit types are data-driven
        force.arrive_tick = in.u32();
        force.airdrop = in.boolean();
        force.drop_x = get_fixed(in); force.drop_y = get_fixed(in);
        force.drop_sequence = in.u32();
        force.count = in.i32();
        force.dropped = in.i32();
        force.launch_tick = in.u32();
        force.transport = in.u32();
        force.released = in.boolean();
        force.route_mode = in.u8();
        force.order_id = in.u32();
        force.port_id = in.u32();
        force.naval_build = in.boolean();
        // The units still to land are counted and put down one at a time, and counted against the
        // side's cap, so there must be a number of them a side could have.
        if (force.count < 1 || force.count > MAX_UNITS_PER_PLAYER || force.dropped < 0 || force.dropped > force.count) return fail();
        inbound_forces_.push_back(force);
    }
    next_transport_order_id_ = in.u32();
    paradrop_sequence_ = in.u32();
    if (!get_int_array(in, ships_lost_) || !get_int_array(in, paradrops_lost_)) return fail();

    // What the layout generator made, who the scenario put on the map, and the delivery rule.
    stage = "layout";
    layout_.villages_generated = in.u32();
    layout_.roads_built = in.u32();
    layout_.feeders_built = in.u32();
    if (!get_ids(in, layout_.feeder_ids)) return fail();
    world_summary_.built = in.boolean();
    for (size_t side = 0; side < 2; ++side) {
        world_summary_.faction[side] = in.i32();
        world_summary_.base[side] = in.u32();
        world_summary_.engineer[side] = in.u32();
    }
    delivery_rule_.enabled = in.boolean();
    delivery_rule_.faction = in.i32();
    delivery_rule_.radius = get_fixed(in);
    // These become a side where they are used.
    if (!names_a_side_or_nobody(world_summary_.faction[0]) || !names_a_side_or_nobody(world_summary_.faction[1]) ||
        !names_a_side_or_nobody(delivery_rule_.faction)) return fail();
    const uint32_t buildings = in.u32();
    if (!plausible(in, buildings, 21)) return fail();
    for (uint32_t i = 0; i < buildings; ++i) {
        GeneratedBuilding building;
        building.x = get_fixed(in); building.y = get_fixed(in);
        building.type = in.u8();
        building.scale_permille = in.u16();
        building.yaw_turns = in.u16();
        layout_.buildings.push_back(building);
    }
    if (!in.ok()) return fail();

    // Managers whose state lives in their own resources.
    stage = "production, combat, ai and orders";
    if (!read_production_state(in, production_manager_.state()) ||
        !read_combat_state(in, combat_manager_.state()) ||
        !read_projectile_state(in, combat_manager_.projectile_manager().state()) ||
        !read_ai_state(in, ai_manager_->state()) ||
        !read_order_state(in, orders_)) return fail();

    // World and infrastructure.
    stage = "world and infrastructure";
    stage = "terrain"; if (!terrain_.read(in)) return fail();
    stage = "roads"; if (!road_network_.read(in)) return fail();
    stage = "power grid"; if (!power_grid_.read(in)) return fail();
    stage = "ports"; if (!port_network_.read(in)) return fail();
    stage = "territorial control"; if (!territorial_control_.read(in)) return fail();
    stage = "control points"; if (!control_point_battle_.read(in)) return fail();
    stage = "reinforcement delivery"; if (!reinforcement_delivery_.read(in)) return fail();
    stage = "requisition"; if (!requisition_manager_.read(in)) return fail();
    stage = "logistics"; if (!logistics_manager_.read(in)) return fail();

    // Movement grids and the spatial index.
    stage = "movement grids";
    stage = "ground grid"; if (!pathfinding_.read(in)) return fail();
    stage = "naval grid"; if (!naval_pathfinding_.read(in)) return fail();
    stage = "air grid"; if (!air_pathfinding_.read(in)) return fail();
    stage = "spatial index"; if (!spatial_grid_.read(in)) return fail();

    // What each side has seen. The maps are configured for the world's size first, as begin_match does.
    stage = "vision";
    vision_active_ = in.boolean();
    vision_revision_ = in.u32();
    vision_terrain_revision_ = in.u32();
    if (!in.ok()) return fail();
    vision_map_ = VisionMap{};   // a simulation that has played before may have these configured
    intel_map_ = VisionMap{};
    if (vision_active_) {
        configure_sight_grids();
    }
    if (!vision_map_.read(in) || !intel_map_.read(in)) return fail();
    for (SightingLog& log : sightings_) {
        log.clear();
        const uint32_t count = in.u32();
        if (!plausible(in, count, 30)) return fail();
        for (uint32_t i = 0; i < count; ++i) {
            const EntityId id = in.u32();
            Sighting sighting;
            sighting.x = get_fixed(in); sighting.y = get_fixed(in);
            sighting.unit_type = in.i32();
            sighting.tick = in.u32();
            sighting.mobile = in.boolean();
            sighting.in_view = in.boolean();
            if (!in.ok() || !log.emplace(id, sighting).second) return fail();
        }
    }
    vision_sources_.clear();
    const uint32_t sources = in.u32();
    if (!plausible(in, sources, 33)) return fail();
    for (uint32_t i = 0; i < sources; ++i) {
        VisionSource source{};
        if (!get_faction(in, source.faction)) return fail();
        source.x = get_fixed(in); source.y = get_fixed(in);
        source.radius = get_fixed(in); source.eye_height = get_fixed(in);
        if (!VisionMap::is_a_height(source.eye_height)) return fail();
        vision_sources_.push_back(source);
    }
    for (uint8_t& cell : contact_grid_) cell = in.u8();
    for (auto& contacts : radar_contacts_) {
        contacts.clear();
        const uint32_t count = in.u32();
        if (!plausible(in, count, 16)) return fail();
        for (uint32_t i = 0; i < count; ++i) {
            const Fixed x = get_fixed(in);
            const Fixed y = get_fixed(in);
            contacts.push_back({x, y});
        }
    }
    const bool stale_heights = in.boolean();
    if (!in.ok()) return fail();
    if (stale_heights) {
        if (!vision_active_ || !vision_map_.read_heights(in) || !intel_map_.read_heights(in)) return fail();
    } else if (vision_active_) {
        // Sampled from the terrain just read, which is the terrain they were sampled from.
        sample_sight_terrain();   // (these heights are current: the revision is already the terrain's)
    }

    // What every entity is made of; each must be an entity the allocator says is alive.
    stage = "components";
    if (!read_components(in, component_manager_)) return fail();
    for (const EntityId id : component_manager_.all_entities()) {
        if (!entity_manager_.is_alive(id)) return fail();
    }
    if (!in.ok()) return fail();

    // What is not state is put back the way the code that made it would have: the hooks the
    // simulation installs on its sub-managers, and the match record, which starts again here.
    if (vision_active_) {
        combat_manager_.set_sight_check([this](FactionId faction, EntityId target) { return is_visible_to(faction, target); });
    }
    if (match_player_post_ != INVALID_ENTITY || match_enemy_post_ != INVALID_ENTITY) {
        match_record_.begin(tick_, Fixed::from_int(command_position_scale_));
        match_record_.set_info("ai_doctrine", ai_manager_->doctrine().key);
        match_record_.set_info("ai_difficulty", ai_manager_->difficulty().key);
        match_record_.set_info("player_post", std::to_string(match_player_post_));
        match_record_.set_info("enemy_post", std::to_string(match_enemy_post_));
    }
    return true;
}

uint64_t Simulation::full_state_hash() const {
    ByteWriter bytes;
    write_full_state(bytes);
    mow::sim::Fnv1a64 hash;
    hash.bytes(bytes.data());
    return hash.digest();
}

}  // namespace rts
