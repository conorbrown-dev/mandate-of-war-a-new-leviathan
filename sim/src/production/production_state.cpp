#include "production/production_state.hpp"

#include <queue>
#include <string>

namespace rts {

namespace {

using mow::sim::ByteReader;
using mow::sim::ByteWriter;

// A count read from a file is checked against what is left, so a corrupt
// length can neither allocate gigabytes nor loop for minutes.
bool plausible_count(const ByteReader& in, uint32_t count, size_t min_bytes_each) {
    return in.ok() && static_cast<uint64_t>(count) * min_bytes_each <= in.remaining();
}

void put_amount(ByteWriter& out, Amount value) { out.i64(value.raw()); }
void put_fixed(ByteWriter& out, Fixed value) { out.i64(value.raw()); }
Fixed get_fixed(ByteReader& in) { return Fixed::from_raw(in.i64()); }
Amount get_amount(ByteReader& in) { return Amount::from_raw(in.i64()); }

void put_resource_node(ByteWriter& out, const ResourceNode& n) {
    put_fixed(out, n.x); put_fixed(out, n.y);
    put_amount(out, n.amount); put_amount(out, n.max_amount);
    out.u8(static_cast<uint8_t>(n.type));
    out.boolean(n.depleted);
}

ResourceNode get_resource_node(ByteReader& in) {
    ResourceNode n{};
    n.x = get_fixed(in); n.y = get_fixed(in);
    n.amount = get_amount(in); n.max_amount = get_amount(in);
    n.type = static_cast<ResourceNode::Type>(in.u8());
    n.depleted = in.boolean();
    return n;
}

void put_extractor(ByteWriter& out, const Extractor& e) {
    put_fixed(out, e.x); put_fixed(out, e.y);
    out.u32(e.resource_node_id);
    put_amount(out, e.extraction_rate);
    out.u32(e.last_extraction_tick);
    out.boolean(e.active);
    out.u32(e.storage_id);
}

Extractor get_extractor(ByteReader& in) {
    Extractor e{};
    e.x = get_fixed(in); e.y = get_fixed(in);
    e.resource_node_id = in.u32();
    e.extraction_rate = get_amount(in);
    e.last_extraction_tick = in.u32();
    e.active = in.boolean();
    e.storage_id = in.u32();
    return e;
}

void put_storage(ByteWriter& out, const Storage& s) {
    put_fixed(out, s.x); put_fixed(out, s.y);
    put_amount(out, s.metal_storage); put_amount(out, s.energy_storage);
    put_amount(out, s.metal_capacity); put_amount(out, s.energy_capacity);
    put_amount(out, s.tactical.materials.current);
    put_amount(out, s.tactical.materials.max);
    put_amount(out, s.tactical.materials.generation_rate);
    put_amount(out, s.tactical.fuel.current);
    put_amount(out, s.tactical.fuel.capacity);
    put_amount(out, s.tactical.power.generation_mw);
    put_amount(out, s.tactical.power.demand_mw);
}

Storage get_storage(ByteReader& in) {
    Storage s{};
    s.x = get_fixed(in); s.y = get_fixed(in);
    s.metal_storage = get_amount(in); s.energy_storage = get_amount(in);
    s.metal_capacity = get_amount(in); s.energy_capacity = get_amount(in);
    s.tactical.materials.current = get_amount(in);
    s.tactical.materials.max = get_amount(in);
    s.tactical.materials.generation_rate = get_amount(in);
    s.tactical.fuel.current = get_amount(in);
    s.tactical.fuel.capacity = get_amount(in);
    s.tactical.power.generation_mw = get_amount(in);
    s.tactical.power.demand_mw = get_amount(in);
    return s;
}

void put_entry(ByteWriter& out, const ConstructionQueueEntry& e) {
    out.u32(e.entity_id);
    out.u8(static_cast<uint8_t>(e.type));
    out.u8(static_cast<uint8_t>(e.unit_type));
    out.u8(static_cast<uint8_t>(e.faction_id));
    out.u32(e.done_ticks);
    put_amount(out, e.total_cost_metal);
    put_amount(out, e.total_cost_energy);
    out.u32(e.total_ticks);
    out.boolean(e.completed);
    out.u8(e.structure_type);
    out.u32(static_cast<uint32_t>(e.display_name.size()));
    for (const char c : e.display_name) out.u8(static_cast<uint8_t>(c));
    put_fixed(out, e.target_x);
    put_fixed(out, e.target_y);
    out.u8(e.graded_structure);
    put_amount(out, e.total_cost_fuel);
    out.boolean(e.pays_as_built);
    put_amount(out, e.paid_metal);
    put_amount(out, e.paid_fuel);
}

bool get_entry(ByteReader& in, ConstructionQueueEntry& e) {
    e.entity_id = in.u32();
    e.type = static_cast<ConstructionQueueEntry::Type>(in.u8());
    if (e.type > ConstructionQueueEntry::Type::UNIT) return false;
    e.unit_type = static_cast<UnitType>(in.u8());
    e.faction_id = static_cast<FactionId>(in.u8());
    if (!names_a_side(e.faction_id)) return false;
    e.done_ticks = in.u32();
    e.total_cost_metal = get_amount(in);
    e.total_cost_energy = get_amount(in);
    e.total_ticks = in.u32();
    // More work done than the job holds cannot happen (a finished job leaves its queue).
    if (e.total_ticks != 0 ? e.done_ticks >= e.total_ticks : e.done_ticks != 0) return false;
    e.completed = in.boolean();
    e.structure_type = in.u8();
    const uint32_t name_size = in.u32();
    if (!plausible_count(in, name_size, 1)) return false;
    e.display_name.clear();
    for (uint32_t i = 0; i < name_size; ++i) e.display_name.push_back(static_cast<char>(in.u8()));
    e.target_x = get_fixed(in);
    e.target_y = get_fixed(in);
    e.graded_structure = in.u8();
    e.total_cost_fuel = get_amount(in);
    e.pays_as_built = in.boolean();
    e.paid_metal = get_amount(in);
    e.paid_fuel = get_amount(in);
    return in.ok();
}

void put_line(ByteWriter& out, const ProductionLine& line) {
    out.u32(line.storage_id);
    put_amount(out, line.build_speed_metal);
    put_amount(out, line.build_speed_energy);
    out.i32(line.active_jobs);
    out.i32(line.max_jobs);
    auto queue = line.queue;  // a queue cannot be walked; copy and drain the copy
    out.u32(static_cast<uint32_t>(queue.size()));
    while (!queue.empty()) {
        put_entry(out, queue.front());
        queue.pop();
    }
}

bool get_line(ByteReader& in, ProductionLine& line) {
    line = ProductionLine{};
    line.storage_id = in.u32();
    line.build_speed_metal = get_amount(in);
    line.build_speed_energy = get_amount(in);
    line.active_jobs = in.i32();
    line.max_jobs = in.i32();
    const uint32_t count = in.u32();
    if (!plausible_count(in, count, 40)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        ConstructionQueueEntry entry{};
        if (!get_entry(in, entry)) return false;
        line.queue.push(std::move(entry));
    }
    return in.ok();
}

void put_transport(ByteWriter& out, const Transport& t) {
    put_fixed(out, t.x); put_fixed(out, t.y);
    put_fixed(out, t.target_x); put_fixed(out, t.target_y);
    put_amount(out, t.metal_cargo); put_amount(out, t.energy_cargo);
    put_amount(out, t.cargo_capacity); put_fixed(out, t.speed);
    out.u8(static_cast<uint8_t>(t.state));
    out.u32(t.source_storage_id);
    out.u32(t.destination_id);
}

Transport get_transport(ByteReader& in) {
    Transport t{};
    t.x = get_fixed(in); t.y = get_fixed(in);
    t.target_x = get_fixed(in); t.target_y = get_fixed(in);
    t.metal_cargo = get_amount(in); t.energy_cargo = get_amount(in);
    t.cargo_capacity = get_amount(in); t.speed = get_fixed(in);
    t.state = static_cast<Transport::State>(in.u8());
    t.source_storage_id = in.u32();
    t.destination_id = in.u32();
    return t;
}

void put_completed(ByteWriter& out, const CompletedConstruction& c) {
    out.u32(c.queue_entity_id);
    out.u8(static_cast<uint8_t>(c.unit_type));
    out.u8(static_cast<uint8_t>(c.faction_id));
    put_fixed(out, c.x); put_fixed(out, c.y);
    out.boolean(c.is_structure);
    out.u8(c.structure_type);
    out.u8(c.graded_structure);
}

CompletedConstruction get_completed(ByteReader& in) {
    CompletedConstruction c{};
    c.queue_entity_id = in.u32();
    c.unit_type = static_cast<UnitType>(in.u8());
    c.faction_id = static_cast<FactionId>(in.u8());
    c.x = get_fixed(in); c.y = get_fixed(in);
    c.is_structure = in.boolean();
    c.structure_type = in.u8();
    c.graded_structure = in.u8();
    return c;
}

template<typename Map, typename Put>
void put_map(ByteWriter& out, const Map& map, Put put) {
    out.u32(static_cast<uint32_t>(map.size()));
    for (const auto& [id, value] : map) {  // ascending id: the map is ordered
        out.u32(static_cast<uint32_t>(id));
        put(out, value);
    }
}

}  // namespace

void write_production_state(ByteWriter& out, const ProductionState& s) {
    put_map(out, s.resource_nodes, put_resource_node);
    put_map(out, s.extractors, put_extractor);
    out.u32(s.next_extractor_id);
    put_map(out, s.storages, put_storage);
    put_map(out, s.production_lines, put_line);
    put_map(out, s.transports, put_transport);
    put_map(out, s.faction_production_lines, [](ByteWriter& o, EntityId line) { o.u32(line); });
    out.i32(s.extraction_count);
    out.i32(s.construction_count);
    out.i32(s.transport_count);
    put_map(out, s.unit_slots, [](ByteWriter& o, int slots) { o.i32(slots); });
    out.u32(static_cast<uint32_t>(s.completed_constructions.size()));
    for (const auto& completed : s.completed_constructions) put_completed(out, completed);
}

bool read_production_state(ByteReader& in, ProductionState& s) {
    s = ProductionState{};
    const auto read_map = [&in](auto& map, size_t min_bytes, auto get) {
        const uint32_t count = in.u32();
        if (!plausible_count(in, count, min_bytes + 4)) return false;
        for (uint32_t i = 0; i < count; ++i) {
            const auto id = in.u32();
            if (!get(map, id)) return false;
        }
        return in.ok();
    };
    // A kind read from a file is one there is: a site of no known kind has no store to put what is
    // taken from it in.
    if (!read_map(s.resource_nodes, 34, [&in](auto& m, uint32_t id) {
            m[id] = get_resource_node(in); return m[id].type <= ResourceNode::Type::ENERGY; })) return false;
    if (!read_map(s.extractors, 37, [&in](auto& m, uint32_t id) { m[id] = get_extractor(in); return true; })) return false;
    s.next_extractor_id = in.u32();
    if (!read_map(s.storages, 104, [&in](auto& m, uint32_t id) { m[id] = get_storage(in); return true; })) return false;
    if (!read_map(s.production_lines, 32, [&in](auto& m, uint32_t id) { return get_line(in, m[id]); })) return false;
    if (!read_map(s.transports, 73, [&in](auto& m, uint32_t id) {
            m[id] = get_transport(in); return m[id].state <= Transport::State::WAITING; })) return false;
    const auto side = [](uint32_t id) { return id <= static_cast<uint32_t>(FactionId::INDUSTRIAL_EXPERIMENTAL); };
    if (!read_map(s.faction_production_lines, 4, [&in, &side](auto& m, uint32_t id) {
            if (!side(id)) return false;
            m[static_cast<FactionId>(id)] = in.u32(); return true; })) return false;
    s.extraction_count = in.i32();
    s.construction_count = in.i32();
    s.transport_count = in.i32();
    if (!read_map(s.unit_slots, 4, [&in, &side](auto& m, uint32_t id) {
            if (!side(id)) return false;
            m[static_cast<FactionId>(id)] = in.i32(); return true; })) return false;
    const uint32_t completed = in.u32();
    if (!plausible_count(in, completed, 25)) return false;
    for (uint32_t i = 0; i < completed; ++i) {
        s.completed_constructions.push_back(get_completed(in));
        if (!names_a_side(s.completed_constructions.back().faction_id)) return false;
    }
    return in.ok();
}

uint64_t hash_production_state(const ProductionState& state) {
    ByteWriter bytes;
    write_production_state(bytes, state);
    mow::sim::Fnv1a64 hash;
    hash.bytes(bytes.data());
    return hash.digest();
}

}  // namespace rts
