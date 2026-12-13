// The whole simulation as bytes, and a hash of those bytes.
//
// Every piece of state that decides what happens next is written here, field by
// field, little-endian, tables in ascending id order. What is deliberately left
// out is listed at the bottom of write_full_state() with the reason, so a
// reader can tell "not state" from "forgotten".
#include "simulation/simulation.hpp"

#include <bit>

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
    out.u32(world_.run.tick);
    out.boolean(world_.run.running);
    out.boolean(world_.run.ai_enabled);
    out.boolean(world_.run.intelligence_tracking);
    // The first observer, and above its four low bits the second one's bit if there is one.
    out.u8(static_cast<uint8_t>(static_cast<unsigned>(world_.run.intelligence_observer) |
                                (static_cast<unsigned>(world_.run.second_observer) << 4)));
    out.i32(world_.run.command_position_scale);
    out.boolean(world_.theater.water_rules);
    put_fixed(out, world_.theater.width);
    put_fixed(out, world_.theater.height);

    // Who exists and what they are worth.
    world_.entities.write(out);
    put_int_array(out, world_.roster.counts);
    out.i32(unit_cap_per_player());

    // Orders in and out.
    put_commands(out, world_.command_log);
    put_commands(out, world_.commands.get_local_commands());

    // The match and how it ends.
    out.u32(world_.match.player_post);
    out.u32(world_.match.enemy_post);
    out.i32(world_.match.result);
    out.i32(world_.match.victory_reason);
    out.u8(static_cast<uint8_t>(world_.match.player_faction));
    out.u8(static_cast<uint8_t>(world_.match.enemy_faction));
    out.u32(world_.match.start_tick);
    state_io::put_ids(out, world_.match.key_sites);
    out.i32(world_.match.key_sites_required);
    out.u32(world_.match.key_site_hold_ticks_required);
    put_int_array(out, world_.match.key_sites_held);
    for (const uint32_t ticks : world_.match.key_site_hold_ticks) out.u32(ticks);

    // Ground sites and supply.
    out.u32(static_cast<uint32_t>(world_.sites.claims.size()));
    for (const SiteClaim& claim : world_.sites.claims) {
        put_fixed(out, claim.x); put_fixed(out, claim.y);
        put_fixed(out, claim.half_x); put_fixed(out, claim.half_y);
        put_fixed(out, claim.pad_height);
        out.u8(claim.earthworks_pending ? 1 : 0);
    }
    out.u32(static_cast<uint32_t>(world_.fuel.captures.size()));
    for (const FuelCapture& capture : world_.fuel.captures) {
        out.u32(capture.unit);
        out.u32(capture.depot);
    }
    out.u32(static_cast<uint32_t>(world_.sites.captures.size()));
    for (const SiteCapture& capture : world_.sites.captures) {
        out.u32(capture.unit);
        out.u32(capture.node);
        out.u32(capture.extractor);
    }
    out.u32(static_cast<uint32_t>(world_.fuel.shipments.size()));
    for (const FuelShipment& shipment : world_.fuel.shipments) {
        out.u8(static_cast<uint8_t>(shipment.faction));
        put_fixed(out, shipment.x); put_fixed(out, shipment.y);
        out.u32(shipment.remaining_ticks);
        out.u32(shipment.transport);
        out.u32(shipment.total_ticks);
        out.u32(shipment.port_id);
    }
    out.boolean(world_.fuel.ground_burn);
    put_int_array(out, world_.fuel.starved);

    // Power work orders.
    out.u32(static_cast<uint32_t>(world_.power_work.tasks.size()));
    for (const PowerTask& task : world_.power_work.tasks) {
        out.u32(task.unit);
        out.u8(static_cast<uint8_t>(task.order));
        out.u32(task.target);
        put_fixed(out, task.x); put_fixed(out, task.y);
    }

    // Forces arriving by transport.
    out.boolean(world_.transport.by_transport);
    for (size_t faction = 0; faction < kSideCount; ++faction) {
        out.boolean(world_.transport.has_landing_zone[faction]);
        put_fixed(out, world_.transport.landing_zones[faction][0]);
        put_fixed(out, world_.transport.landing_zones[faction][1]);
        for (const TransportRoute& route : world_.transport.routes[faction]) {
            out.boolean(route.enabled);
            put_fixed(out, route.entry_x); put_fixed(out, route.entry_y);
            put_fixed(out, route.terminal_x); put_fixed(out, route.terminal_y);
        }
    }
    out.u32(static_cast<uint32_t>(world_.transport.inbound.size()));
    for (const InboundForce& force : world_.transport.inbound) {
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
    out.u32(world_.transport.next_order_id);
    out.u32(world_.transport.paradrop_sequence);
    put_int_array(out, world_.transport.ships_lost);
    put_int_array(out, world_.transport.paradrops_lost);

    // What the layout generator made.
    out.u32(world_.layout.villages_generated);
    out.u32(world_.layout.roads_built);
    out.u32(world_.layout.feeders_built);
    state_io::put_ids(out, world_.layout.feeder_ids);
    out.boolean(world_.summary.built);
    for (size_t side = 0; side < 2; ++side) {
        out.i32(world_.summary.faction[side]);
        out.u32(world_.summary.base[side]);
        out.u32(world_.summary.engineer[side]);
    }
    out.boolean(world_.delivery_rule.enabled);
    out.i32(world_.delivery_rule.faction);
    put_fixed(out, world_.delivery_rule.radius);
    out.u32(static_cast<uint32_t>(world_.layout.buildings.size()));
    for (const GeneratedBuilding& building : world_.layout.buildings) {
        put_fixed(out, building.x); put_fixed(out, building.y);
        out.u8(building.type);
        out.u16(building.scale_permille);
        out.u16(building.yaw_turns);
    }

    // Managers whose state lives in their own resources.
    write_production_state(out, world_.production);
    write_combat_state(out, collect_combat_state(world_.components, world_.damaged_entities));
    write_projectile_state(out, world_.projectiles);
    write_ai_state(out, ai_manager_->state());
    write_orders(out, world_.components, world_.build_log.placed);

    // World and infrastructure.
    world_.terrain.write(out);
    world_.roads.write(out);
    world_.power_grid.write(out);
    world_.ports.write(out);
    write_territory(out, world_.territory, collect_capabilities(world_.components));
    write_unit_groups(out, collect_groups(world_.components));
    world_.control_points.write(out);
    world_.reinforcement_delivery.write(out);
    write_requisitions(out, world_.requisitions);
    write_logistics(out, world_.logistics, &world_.components);

    // Movement grids and the spatial index.
    world_.grids.ground.write(out);
    world_.grids.naval.write(out);
    world_.grids.air.write(out);
    world_.spatial.write(out);

    // What each side has seen. Sightings are the shared memory the player's map
    // and the AI both read; the vision maps are refreshed every few ticks, so
    // between refreshes they are state, not something to recompute.
    out.boolean(world_.sight.active);
    out.u32(world_.sight.revision);
    out.u32(world_.sight.terrain_revision);
    world_.sight.vision.write(out);
    world_.sight.intel.write(out);
    for (const SightingLog& log : world_.sight.sightings) {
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
    out.u32(static_cast<uint32_t>(world_.sight.sources.size()));
    for (const VisionSource& source : world_.sight.sources) {
        out.u8(static_cast<uint8_t>(source.faction));
        put_fixed(out, source.x); put_fixed(out, source.y);
        put_fixed(out, source.radius); put_fixed(out, source.eye_height);
    }
    for (const uint8_t cell : world_.contacts.cells) out.u8(cell);
    for (const auto& contacts : world_.sight.radar_contacts) {
        out.u32(static_cast<uint32_t>(contacts.size()));
        for (const auto& contact : contacts) { put_fixed(out, contact[0]); put_fixed(out, contact[1]); }
    }
    // The vision maps hold terrain heights sampled at some revision. They are a function of the
    // terrain, except in the few ticks after the terrain changed and before the next refresh,
    // when they are older than it. Only then are they written.
    const bool stale_vision_heights = world_.sight.active && world_.sight.terrain_revision != world_.terrain.revision();
    out.boolean(stale_vision_heights);
    if (stale_vision_heights) {
        world_.sight.vision.write_heights(out);
        world_.sight.intel.write_heights(out);
    }

    // What every entity is made of: all component data, in ascending entity id.
    write_components(out, world_.components);

    // Not written, and why:
    //  - presentation only, never read by a rule: world_.events.combat, world_.events.radio
    //    and their sequence numbers, world_.events.air_threats (it only triggers a radio
    //    call), world_.fuel.reasons and world_.power_work.notices (HUD text).
    //  - the output record of the match, not an input to it: world_.match_record.
    //  - the playback script and its cursor (play_back_commands): how orders are being supplied
    //    from outside, like the network port, not the match. A replay run and the match it
    //    replays must hash alike, which they could not if the script were in the hash.
    //  - rebuilt on every use from the state above: world_.observers.by_side.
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
    world_.run.tick = in.u32();
    world_.run.running = in.boolean();
    world_.run.ai_enabled = in.boolean();
    world_.run.intelligence_tracking = in.boolean();
    {
        const uint8_t observers = in.u8();
        const uint8_t first = observers & 0xFu, second = static_cast<uint8_t>(observers >> 4);
        // One bit at most for the second, of a side after the first.
        if (first >= kFactionValues || second >= (1u << kFactionValues) || std::popcount(second) > 1 ||
            (second != 0 && second <= (1u << first))) return fail();
        world_.run.intelligence_observer = static_cast<FactionId>(first);
        world_.run.second_observer = second;
    }
    world_.run.command_position_scale = in.i32();
    if (world_.run.command_position_scale != 1 && world_.run.command_position_scale != kFineCommandScale) return fail();
    world_.theater.water_rules = in.boolean();
    world_.theater.width = get_fixed(in);
    world_.theater.height = get_fixed(in);
    // The sight grids are made from these two, further down, so their size is checked before
    // anything is made from it. Zero is a theatre that was never sized.
    const Fixed widest = Fixed::from_int(int64_t{kLargestTheaterKm} * 1000);
    if (world_.theater.width < Fixed::zero() || world_.theater.width > widest || world_.theater.height < Fixed::zero() || world_.theater.height > widest) {
        return fail();
    }

    // Who exists and what they are worth.
    stage = "entities";
    if (!world_.entities.read(in)) return fail();
    if (!get_int_array(in, world_.roster.counts)) return fail();
    world_.roster.cap_override = in.i32();

    // Orders in and out.
    stage = "commands";
    std::vector<InputCommand> local_commands;
    if (!get_commands(in, world_.command_log) || !get_commands(in, local_commands)) return fail();
    world_.commands.clear();
    if (!world_.commands.inject_local_commands(local_commands)) return fail();

    // The match and how it ends.
    stage = "match";
    world_.match.player_post = in.u32();
    world_.match.enemy_post = in.u32();
    world_.match.result = in.i32();
    world_.match.victory_reason = in.i32();
    if (!get_faction(in, world_.match.player_faction) || !get_faction(in, world_.match.enemy_faction)) return fail();
    world_.match.start_tick = in.u32();
    if (!get_ids(in, world_.match.key_sites)) return fail();
    world_.match.key_sites_required = in.i32();
    world_.match.key_site_hold_ticks_required = in.u32();
    if (!get_int_array(in, world_.match.key_sites_held)) return fail();
    for (uint32_t& ticks : world_.match.key_site_hold_ticks) ticks = in.u32();

    // Ground sites and supply.
    stage = "sites and supply";
    const uint32_t claims = in.u32();
    if (!plausible(in, claims, 41)) return fail();
    for (uint32_t i = 0; i < claims; ++i) {
        SiteClaim claim{};
        claim.x = get_fixed(in); claim.y = get_fixed(in);
        claim.half_x = get_fixed(in); claim.half_y = get_fixed(in);
        claim.pad_height = get_fixed(in);
        if (!VisionMap::is_a_height(claim.pad_height)) return fail();   // earthworks give the ground this height
        const uint8_t pending = in.u8();
        if (pending > 1) return fail();
        claim.earthworks_pending = pending == 1;
        world_.sites.claims.push_back(claim);
    }
    const uint32_t fuel_captures = in.u32();
    if (!plausible(in, fuel_captures, 8)) return fail();
    for (uint32_t i = 0; i < fuel_captures; ++i) {
        FuelCapture capture;
        capture.unit = in.u32();
        capture.depot = in.u32();
        world_.fuel.captures.push_back(capture);
    }
    const uint32_t site_captures = in.u32();
    if (!plausible(in, site_captures, 12)) return fail();
    for (uint32_t i = 0; i < site_captures; ++i) {
        SiteCapture capture;
        capture.unit = in.u32();
        capture.node = in.u32();
        capture.extractor = in.u32();
        world_.sites.captures.push_back(capture);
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
        world_.fuel.shipments.push_back(shipment);
    }
    world_.fuel.ground_burn = in.boolean();
    if (!get_int_array(in, world_.fuel.starved)) return fail();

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
        world_.power_work.tasks.push_back(task);
    }

    // Forces arriving by transport.
    stage = "transport";
    world_.transport.by_transport = in.boolean();
    for (size_t faction = 0; faction < kSideCount; ++faction) {
        world_.transport.has_landing_zone[faction] = in.boolean();
        world_.transport.landing_zones[faction][0] = get_fixed(in);
        world_.transport.landing_zones[faction][1] = get_fixed(in);
        for (TransportRoute& route : world_.transport.routes[faction]) {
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
        world_.transport.inbound.push_back(force);
    }
    world_.transport.next_order_id = in.u32();
    world_.transport.paradrop_sequence = in.u32();
    if (!get_int_array(in, world_.transport.ships_lost) || !get_int_array(in, world_.transport.paradrops_lost)) return fail();

    // What the layout generator made, who the scenario put on the map, and the delivery rule.
    stage = "layout";
    world_.layout.villages_generated = in.u32();
    world_.layout.roads_built = in.u32();
    world_.layout.feeders_built = in.u32();
    if (!get_ids(in, world_.layout.feeder_ids)) return fail();
    world_.summary.built = in.boolean();
    for (size_t side = 0; side < 2; ++side) {
        world_.summary.faction[side] = in.i32();
        world_.summary.base[side] = in.u32();
        world_.summary.engineer[side] = in.u32();
    }
    world_.delivery_rule.enabled = in.boolean();
    world_.delivery_rule.faction = in.i32();
    world_.delivery_rule.radius = get_fixed(in);
    // These become a side where they are used.
    if (!names_a_side_or_nobody(world_.summary.faction[0]) || !names_a_side_or_nobody(world_.summary.faction[1]) ||
        !names_a_side_or_nobody(world_.delivery_rule.faction)) return fail();
    const uint32_t buildings = in.u32();
    if (!plausible(in, buildings, 21)) return fail();
    for (uint32_t i = 0; i < buildings; ++i) {
        GeneratedBuilding building;
        building.x = get_fixed(in); building.y = get_fixed(in);
        building.type = in.u8();
        building.scale_permille = in.u16();
        building.yaw_turns = in.u16();
        world_.layout.buildings.push_back(building);
    }
    if (!in.ok()) return fail();

    // Managers whose state lives in their own resources.
    stage = "production, combat, ai and orders";
    // The tables that are components in a match are given to them once those are read.
    OrderState orders;
    CombatState combat;
    CapabilityTable capabilities;
    GroupTable groups;
    LogisticsTables logistics;
    if (!read_production_state(in, world_.production) ||
        !read_combat_state(in, combat) ||
        !read_projectile_state(in, world_.projectiles) ||
        !read_ai_state(in, ai_manager_->state()) ||
        !read_order_state(in, orders)) return fail();

    // World and infrastructure.
    stage = "world and infrastructure";
    stage = "terrain"; if (!world_.terrain.read(in)) return fail();
    stage = "roads"; if (!world_.roads.read(in)) return fail();
    stage = "power grid"; if (!world_.power_grid.read(in)) return fail();
    stage = "ports"; if (!world_.ports.read(in)) return fail();
    stage = "territorial control"; if (!read_territory(in, world_.territory, capabilities)) return fail();
    stage = "unit groups"; if (!read_unit_groups(in, groups)) return fail();
    stage = "control points"; if (!world_.control_points.read(in)) return fail();
    stage = "reinforcement delivery"; if (!world_.reinforcement_delivery.read(in)) return fail();
    stage = "requisition"; if (!read_requisitions(in, world_.requisitions)) return fail();
    stage = "logistics"; if (!read_logistics(in, world_.logistics, logistics)) return fail();

    // Movement grids and the spatial index.
    stage = "movement grids";
    stage = "ground grid"; if (!world_.grids.ground.read(in)) return fail();
    stage = "naval grid"; if (!world_.grids.naval.read(in)) return fail();
    stage = "air grid"; if (!world_.grids.air.read(in)) return fail();
    stage = "spatial index"; if (!world_.spatial.read(in)) return fail();

    // What each side has seen. The maps are configured for the world's size first, as begin_match does.
    stage = "vision";
    world_.sight.active = in.boolean();
    world_.sight.revision = in.u32();
    world_.sight.terrain_revision = in.u32();
    if (!in.ok()) return fail();
    world_.sight.vision = VisionMap{};   // a simulation that has played before may have these configured
    world_.sight.intel = VisionMap{};
    if (world_.sight.active) {
        configure_sight_grids();
    }
    if (!world_.sight.vision.read(in) || !world_.sight.intel.read(in)) return fail();
    for (SightingLog& log : world_.sight.sightings) {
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
    world_.sight.sources.clear();
    const uint32_t sources = in.u32();
    if (!plausible(in, sources, 33)) return fail();
    for (uint32_t i = 0; i < sources; ++i) {
        VisionSource source{};
        if (!get_faction(in, source.faction)) return fail();
        source.x = get_fixed(in); source.y = get_fixed(in);
        source.radius = get_fixed(in); source.eye_height = get_fixed(in);
        if (!VisionMap::is_a_height(source.eye_height)) return fail();
        world_.sight.sources.push_back(source);
    }
    for (uint8_t& cell : world_.contacts.cells) cell = in.u8();
    for (auto& contacts : world_.sight.radar_contacts) {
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
        if (!world_.sight.active || !world_.sight.vision.read_heights(in) || !world_.sight.intel.read_heights(in)) return fail();
    } else if (world_.sight.active) {
        // Sampled from the terrain just read, which is the terrain they were sampled from.
        sample_sight_terrain();   // (these heights are current: the revision is already the terrain's)
    }

    // What every entity is made of; each must be an entity the allocator says is alive.
    stage = "components";
    if (!read_components(in, world_.components)) return fail();
    for (const EntityId id : world_.components.all_entities()) {
        if (!world_.entities.is_alive(id)) return fail();
    }
    if (!in.ok()) return fail();
    // (After the check above: a flight or a list of builds may be kept for an entity that has just
    // ended.)
    place_orders(std::move(orders), world_.components, world_.build_log.placed);
    place_combat_state(std::move(combat), world_.components, world_.damaged_entities);
    place_capabilities(std::move(capabilities), world_.components);
    for (const auto& [unit, group] : groups) {   // a group outlives none of its members
        (void)group;
        if (!world_.entities.is_alive(unit)) return fail();
    }
    place_groups(groups, world_.components);
    place_logistics_tables(world_.components, std::move(logistics));

    // What is not state is put back the way the code that made it would have: the match record,
    // which starts again here.
    if (world_.match.player_post != INVALID_ENTITY || world_.match.enemy_post != INVALID_ENTITY) {
        world_.match_record.begin(world_.run.tick, Fixed::from_int(world_.run.command_position_scale));
        world_.match_record.set_info("ai_doctrine", ai_manager_->doctrine().key);
        world_.match_record.set_info("ai_difficulty", ai_manager_->difficulty().key);
        world_.match_record.set_info("player_post", std::to_string(world_.match.player_post));
        world_.match_record.set_info("enemy_post", std::to_string(world_.match.enemy_post));
    }
    return true;
}

uint64_t Simulation::full_state_hash() const {
    hash_bytes_.clear();
    write_full_state(hash_bytes_);
    mow::sim::Fnv1a64 hash;
    hash.bytes(hash_bytes_.data());
    return hash.digest();
}

}  // namespace rts
