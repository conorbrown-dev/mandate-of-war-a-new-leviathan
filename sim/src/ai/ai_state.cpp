#include "ai/ai_state.hpp"

#include <string>

#include "util/state_io.hpp"

namespace rts {

namespace {

using mow::sim::ByteReader;
using mow::sim::ByteWriter;
using state_io::get_amount;
using state_io::get_fixed;
using state_io::put_amount;
using state_io::put_fixed;

// A count read from a file may not claim more elements than bytes remain.
bool plausible(const ByteReader& in, uint64_t count, size_t min_bytes_each) {
    return in.ok() && count * min_bytes_each <= in.remaining();
}

void put_string(ByteWriter& out, const std::string& text) {
    out.u32(static_cast<uint32_t>(text.size()));
    for (const char c : text) out.u8(static_cast<uint8_t>(c));
}

bool get_string(ByteReader& in, std::string& text) {
    const uint32_t size = in.u32();
    if (!plausible(in, size, 1)) return false;
    text.clear();
    for (uint32_t i = 0; i < size; ++i) text.push_back(static_cast<char>(in.u8()));
    return in.ok();
}

void put_ids(ByteWriter& out, const std::vector<EntityId>& ids) {
    out.u32(static_cast<uint32_t>(ids.size()));
    for (const EntityId id : ids) out.u32(id);
}

bool get_ids(ByteReader& in, std::vector<EntityId>& ids) {
    ids.clear();
    const uint32_t count = in.u32();
    if (!plausible(in, count, 4)) return false;
    for (uint32_t i = 0; i < count; ++i) ids.push_back(in.u32());
    return in.ok();
}

void put_set(ByteWriter& out, const std::set<EntityId>& ids) {
    out.u32(static_cast<uint32_t>(ids.size()));
    for (const EntityId id : ids) out.u32(id);  // ascending: the set is ordered
}

bool get_set(ByteReader& in, std::set<EntityId>& ids) {
    ids.clear();
    const uint32_t count = in.u32();
    if (!plausible(in, count, 4)) return false;
    for (uint32_t i = 0; i < count; ++i) ids.insert(in.u32());
    return in.ok();
}

void put_tasks(ByteWriter& out, const std::map<EntityId, AiScoutTask>& tasks) {
    out.u32(static_cast<uint32_t>(tasks.size()));
    for (const auto& [id, task] : tasks) {
        out.u32(id);
        out.u64(task.sector);
        out.u32(task.tasked_tick);
    }
}

bool get_tasks(ByteReader& in, std::map<EntityId, AiScoutTask>& tasks) {
    tasks.clear();
    const uint32_t count = in.u32();
    if (!plausible(in, count, 16)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const EntityId id = in.u32();
        AiScoutTask task;
        task.sector = static_cast<size_t>(in.u64());
        task.tasked_tick = in.u32();
        tasks[id] = task;
    }
    return in.ok();
}

void put_doctrine(ByteWriter& out, const AIDoctrine& d) {
    put_string(out, d.key);
    put_string(out, d.name);
    out.i32(d.first_wave);
    out.i32(d.wave_growth);
    out.i32(d.max_wave);
    out.i32(d.home_guard);
    put_fixed(out, d.defence_radius);
    out.u8(static_cast<uint8_t>(d.unit_preference));
    out.i32(d.scouts_wanted);
    out.i32(d.paradrop_stick);
    out.u32(d.first_recon_flight_ticks);
    out.u32(d.recon_flight_interval_ticks);
    out.i32(d.queue_depth);
    out.boolean(d.save_for_recon_flight);
    out.boolean(d.attack_only_known_enemy);
}

bool get_doctrine(ByteReader& in, AIDoctrine& d) {
    d = AIDoctrine{};
    if (!get_string(in, d.key) || !get_string(in, d.name)) return false;
    d.first_wave = in.i32();
    d.wave_growth = in.i32();
    d.max_wave = in.i32();
    d.home_guard = in.i32();
    d.defence_radius = get_fixed(in);
    const uint8_t preference = in.u8();
    if (preference > static_cast<uint8_t>(AIDoctrine::UnitPreference::MIXED)) return false;
    d.unit_preference = static_cast<AIDoctrine::UnitPreference>(preference);
    d.scouts_wanted = in.i32();
    d.paradrop_stick = in.i32();
    d.first_recon_flight_ticks = in.u32();
    d.recon_flight_interval_ticks = in.u32();
    d.queue_depth = in.i32();
    d.save_for_recon_flight = in.boolean();
    d.attack_only_known_enemy = in.boolean();
    return in.ok();
}

void put_difficulty(ByteWriter& out, const AIDifficulty& d) {
    put_string(out, d.key);
    put_string(out, d.name);
    out.u32(d.decision_ticks);
    out.u32(d.reaction_ticks);
    out.i32(d.orders_per_decision);
    put_amount(out, d.retreat_health);
    out.u32(d.scout_retask_ticks);
}

bool get_difficulty(ByteReader& in, AIDifficulty& d) {
    d = AIDifficulty{};
    if (!get_string(in, d.key) || !get_string(in, d.name)) return false;
    d.decision_ticks = in.u32();
    d.reaction_ticks = in.u32();
    d.orders_per_decision = in.i32();
    d.retreat_health = get_amount(in);
    d.scout_retask_ticks = in.u32();
    return in.ok();
}

} // namespace

void write_ai_state(ByteWriter& out, const AiState& s) {
    out.u8(static_cast<uint8_t>(s.faction_id));
    put_ids(out, s.visible_units);
    put_ids(out, s.enemy_units);
    out.u32(static_cast<uint32_t>(s.army_groups.size()));
    for (const auto& group : s.army_groups) put_ids(out, group);
    out.u32(s.focus_target);
    out.u32(s.expansion_target);
    put_fixed(out, s.front_x); put_fixed(out, s.front_y);
    put_fixed(out, s.staging_x); put_fixed(out, s.staging_y);

    out.boolean(s.assault_active);
    put_fixed(out, s.area_min_x); put_fixed(out, s.area_min_y);
    put_fixed(out, s.area_max_x); put_fixed(out, s.area_max_y);
    out.u32(static_cast<uint32_t>(s.sectors.size()));
    for (const AiSector& sector : s.sectors) {
        put_fixed(out, sector.x);
        put_fixed(out, sector.y);
        out.u32(sector.last_seen_tick);
        out.u32(sector.last_tasked_tick);
    }
    put_tasks(out, s.scout_tasks);
    put_tasks(out, s.sweep_tasks);
    put_fixed(out, s.sweep_x); put_fixed(out, s.sweep_y);
    out.u32(s.next_sweep_tick);
    out.i32(s.scouts_on_order);
    put_set(out, s.arrived_scouts);

    out.u32(s.next_flight_tick);
    out.i32(s.recon_flights_ordered);
    out.i32(s.airfield_orders);
    out.i32(s.fuel_shipments_ordered);
    out.u32(s.next_fuel_order_tick);
    out.u32(s.next_airfield_tick);
    out.u32(s.next_paradrop_tick);
    out.i32(s.paradrops_ordered);

    out.boolean(s.sites_surveyed);
    put_set(out, s.unknown_sites);
    put_set(out, s.enemy_sites);

    out.i32(s.next_wave_size);
    out.i32(s.wave_growth);
    out.i32(s.max_wave);
    out.i32(s.scenario_first_wave);
    out.i32(s.scenario_wave_growth);
    out.i32(s.scenario_max_wave);
    out.i32(s.waves_launched);

    put_doctrine(out, s.doctrine);
    put_difficulty(out, s.difficulty);

    put_set(out, s.home_guard);
    put_set(out, s.port_squad);
    out.u32(s.port_target);
    out.u32(s.port_repair_target);
    out.u32(s.next_repair_order_tick);
    out.i32(s.port_repair_orders);
    out.i32(s.sea_orders);

    out.u32(static_cast<uint32_t>(s.first_seen.size()));
    for (const auto& [id, tick] : s.first_seen) {
        out.u32(id);
        out.u32(tick);
    }
    out.u64(s.order_cursor);
    out.u64(s.mixed_cursor);
    out.u32(s.expansion_unit);
    put_set(out, s.committed);

    out.u32(s.ticks_since_decision);
    out.u32(s.decision_interval_ticks);
    out.boolean(s.objective_set);
    put_fixed(out, s.objective_x);
    put_fixed(out, s.objective_y);
}

bool read_ai_state(ByteReader& in, AiState& s) {
    s = AiState{};
    s.faction_id = static_cast<FactionId>(in.u8());
    if (!names_a_side(s.faction_id)) return false;   // the sight maps are asked by this number
    if (!get_ids(in, s.visible_units) || !get_ids(in, s.enemy_units)) return false;
    const uint32_t groups = in.u32();
    if (!plausible(in, groups, 4)) return false;
    s.army_groups.resize(groups);
    for (auto& group : s.army_groups) {
        if (!get_ids(in, group)) return false;
    }
    s.focus_target = in.u32();
    s.expansion_target = in.u32();
    s.front_x = get_fixed(in); s.front_y = get_fixed(in);
    s.staging_x = get_fixed(in); s.staging_y = get_fixed(in);

    s.assault_active = in.boolean();
    s.area_min_x = get_fixed(in); s.area_min_y = get_fixed(in);
    s.area_max_x = get_fixed(in); s.area_max_y = get_fixed(in);
    const uint32_t sectors = in.u32();
    if (!plausible(in, sectors, 16)) return false;
    for (uint32_t i = 0; i < sectors; ++i) {
        AiSector sector;
        sector.x = get_fixed(in);
        sector.y = get_fixed(in);
        sector.last_seen_tick = in.u32();
        sector.last_tasked_tick = in.u32();
        s.sectors.push_back(sector);
    }
    if (!get_tasks(in, s.scout_tasks) || !get_tasks(in, s.sweep_tasks)) return false;
    s.sweep_x = get_fixed(in); s.sweep_y = get_fixed(in);
    s.next_sweep_tick = in.u32();
    s.scouts_on_order = in.i32();
    if (!get_set(in, s.arrived_scouts)) return false;

    s.next_flight_tick = in.u32();
    s.recon_flights_ordered = in.i32();
    s.airfield_orders = in.i32();
    s.fuel_shipments_ordered = in.i32();
    s.next_fuel_order_tick = in.u32();
    s.next_airfield_tick = in.u32();
    s.next_paradrop_tick = in.u32();
    s.paradrops_ordered = in.i32();

    s.sites_surveyed = in.boolean();
    if (!get_set(in, s.unknown_sites) || !get_set(in, s.enemy_sites)) return false;

    s.next_wave_size = in.i32();
    s.wave_growth = in.i32();
    s.max_wave = in.i32();
    s.scenario_first_wave = in.i32();
    s.scenario_wave_growth = in.i32();
    s.scenario_max_wave = in.i32();
    s.waves_launched = in.i32();

    if (!get_doctrine(in, s.doctrine) || !get_difficulty(in, s.difficulty)) return false;

    if (!get_set(in, s.home_guard) || !get_set(in, s.port_squad)) return false;
    s.port_target = in.u32();
    s.port_repair_target = in.u32();
    s.next_repair_order_tick = in.u32();
    s.port_repair_orders = in.i32();
    s.sea_orders = in.i32();

    const uint32_t seen = in.u32();
    if (!plausible(in, seen, 8)) return false;
    for (uint32_t i = 0; i < seen; ++i) {
        const EntityId id = in.u32();
        s.first_seen[id] = in.u32();
    }
    s.order_cursor = static_cast<size_t>(in.u64());
    s.mixed_cursor = static_cast<size_t>(in.u64());
    s.expansion_unit = in.u32();
    if (!get_set(in, s.committed)) return false;

    s.ticks_since_decision = in.u32();
    s.decision_interval_ticks = in.u32();
    if (s.decision_interval_ticks == 0) return false;   // it divides
    s.objective_set = in.boolean();
    s.objective_x = get_fixed(in);
    s.objective_y = get_fixed(in);
    return in.ok();
}

} // namespace rts
