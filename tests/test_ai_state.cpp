#include <stdexcept>
#include <vector>

#include "ai/ai_manager.hpp"
#include "ai/ai_state.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

std::vector<uint8_t> bytes_of(const AiState& state) {
    mow::sim::ByteWriter out;
    write_ai_state(out, state);
    return out.data();
}

Fixed at(int metres) { return Fixed::from_int(metres); }

// Something in every field, so a round trip and a change check have work to do.
AiState sample() {
    AiState s;
    s.faction_id = FactionId::ELITE_PRECISION;
    s.visible_units = {3, 9, 12};
    s.enemy_units = {40, 41};
    s.army_groups = {{3, 9}, {12}};
    s.focus_target = 40;
    s.expansion_target = 7;
    s.front_x = at(1); s.front_y = at(2); s.staging_x = at(3); s.staging_y = at(4);
    s.assault_active = true;
    s.area_min_x = at(-10); s.area_min_y = at(-20); s.area_max_x = at(30); s.area_max_y = at(40);
    s.sectors = {AiSector{at(5), at(6), 100, 200}, AiSector{at(7), at(8), 300, 400}};
    s.scout_tasks[9] = AiScoutTask{1, 150};
    s.sweep_tasks[3] = AiScoutTask{0, 160};
    s.sweep_x = at(11); s.sweep_y = at(12);
    s.next_sweep_tick = 500;
    s.scouts_on_order = 2;
    s.arrived_scouts = {9};
    s.next_flight_tick = 600; s.recon_flights_ordered = 1; s.airfield_orders = 2; s.fuel_shipments_ordered = 3;
    s.next_fuel_order_tick = 700; s.next_airfield_tick = 800; s.next_paradrop_tick = 900; s.paradrops_ordered = 4;
    s.sites_surveyed = true;
    s.unknown_sites = {21, 22}; s.enemy_sites = {23};
    s.next_wave_size = 6; s.wave_growth = 2; s.max_wave = 20;
    s.scenario_first_wave = 4; s.scenario_wave_growth = 1; s.scenario_max_wave = 16;
    s.waves_launched = 3;
    s.doctrine.key = "rush"; s.doctrine.name = "Rush"; s.doctrine.first_wave = 8; s.doctrine.home_guard = 2;
    s.doctrine.unit_preference = AIDoctrine::UnitPreference::MIXED;
    s.difficulty.key = "hard"; s.difficulty.name = "Hard"; s.difficulty.reaction_ticks = 10;
    s.home_guard = {3}; s.port_squad = {9, 12};
    s.port_target = 77; s.port_repair_target = 78; s.next_repair_order_tick = 1000; s.port_repair_orders = 1; s.sea_orders = 2;
    s.first_seen[40] = 123; s.first_seen[41] = 130;
    s.order_cursor = 5; s.mixed_cursor = 6;
    s.expansion_unit = 9;
    s.committed = {3, 9};
    s.ticks_since_decision = 5; s.decision_interval_ticks = 10;
    s.objective_set = true; s.objective_x = at(13); s.objective_y = at(14);
    return s;
}
}  // namespace

TEST(ai_state_round_trips_byte_for_byte) {
    const auto written = bytes_of(sample());
    AiState restored;
    mow::sim::ByteReader reader(written);
    check(read_ai_state(reader, restored), "a buffer we wrote reads back");
    check(reader.remaining() == 0, "the whole buffer is consumed");
    check(bytes_of(restored) == written, "writing the restored state gives the same bytes");
    check(restored.doctrine.key == "rush" && restored.difficulty.name == "Hard", "style and difficulty survive");
    check(restored.army_groups.size() == 2 && restored.army_groups[0].size() == 2, "army groups survive");
    check(restored.committed.count(9) == 1 && restored.first_seen.at(41) == 130, "sets and maps survive");
}

TEST(ai_state_refuses_short_and_hostile_buffers) {
    const auto written = bytes_of(sample());
    for (const size_t keep : {size_t{0}, size_t{1}, size_t{20}, written.size() / 2, written.size() - 1}) {
        std::vector<uint8_t> cut(written.begin(), written.begin() + static_cast<std::ptrdiff_t>(keep));
        AiState state;
        mow::sim::ByteReader reader(cut);
        check(!read_ai_state(reader, state), "a truncated buffer is refused");
    }
    std::vector<uint8_t> hostile{0, 0xFF, 0xFF, 0xFF, 0xFF};
    AiState state;
    mow::sim::ByteReader reader(hostile);
    check(!read_ai_state(reader, state), "an absurd element count is refused");
}

TEST(the_ai_decides_every_whole_number_of_ticks_and_never_every_none) {
    AIManager manager;
    AIDifficulty difficulty;
    const auto interval = [&](float seconds) {
        difficulty.decision_ticks = ai_ticks(fx_amount(seconds));
        manager.set_difficulty(difficulty);
        return manager.state().decision_interval_ticks;
    };
    check(interval(0.5f) == 10 && interval(1.0f) == 20 && interval(3.0f) == 60, "the shipped difficulties are exact");
    check(interval(0.12f) == 2, "anything else is the nearest tick");
    check(interval(0.001f) == 1, "and at least one");

    // A save naming an interval of no ticks would divide by zero, so it is refused.
    AiState broken = sample();
    broken.decision_interval_ticks = 0;
    const auto written = bytes_of(broken);
    AiState restored;
    mow::sim::ByteReader reader(written);
    check(!read_ai_state(reader, restored), "refused");
}

TEST(ai_state_does_not_depend_on_insertion_order) {
    AiState forward, backward;
    for (const EntityId id : {5u, 1u, 9u, 3u}) {
        forward.committed.insert(id);
        forward.first_seen[id] = id;
    }
    for (const EntityId id : {3u, 9u, 1u, 5u}) {
        backward.committed.insert(id);
        backward.first_seen[id] = id;
    }
    check(bytes_of(forward) == bytes_of(backward), "insertion order is not part of the state");
    std::vector<EntityId> seen(forward.committed.begin(), forward.committed.end());
    check((seen == std::vector<EntityId>{1, 3, 5, 9}), "iteration is in ascending id order");
}

TEST(every_ai_field_is_covered_by_the_bytes) {
    const auto reference = bytes_of(sample());
    int checked = 0;
    const auto changed = [&](auto mutate) {
        auto s = sample();
        mutate(s);
        ++checked;
        return bytes_of(s) != reference;
    };
    check(!changed([](AiState&) {}), "an untouched copy matches");
    check(changed([](AiState& s) { s.faction_id = FactionId::MASS_WARFARE; }), "faction");
    check(changed([](AiState& s) { s.visible_units.push_back(1); }), "visible units");
    check(changed([](AiState& s) { s.enemy_units.clear(); }), "enemy units");
    check(changed([](AiState& s) { s.army_groups[1].push_back(2); }), "army groups");
    check(changed([](AiState& s) { s.focus_target = 1; }), "focus target");
    check(changed([](AiState& s) { s.expansion_target = 1; }), "expansion target");
    check(changed([](AiState& s) { s.front_x += at(1); }), "front");
    check(changed([](AiState& s) { s.staging_y += at(1); }), "staging");
    check(changed([](AiState& s) { s.assault_active = false; }), "assault flag");
    check(changed([](AiState& s) { s.area_max_y += at(1); }), "search area");
    check(changed([](AiState& s) { s.sectors[1].last_seen_tick += 1; }), "sector last seen");
    check(changed([](AiState& s) { s.sectors[0].last_tasked_tick += 1; }), "sector last tasked");
    check(changed([](AiState& s) { s.scout_tasks[9].sector = 0; }), "scout task");
    check(changed([](AiState& s) { s.sweep_tasks[3].tasked_tick += 1; }), "sweep task");
    check(changed([](AiState& s) { s.sweep_x += at(1); }), "sweep point");
    check(changed([](AiState& s) { s.next_sweep_tick += 1; }), "next sweep");
    check(changed([](AiState& s) { s.scouts_on_order += 1; }), "scouts on order");
    check(changed([](AiState& s) { s.arrived_scouts.clear(); }), "arrived scouts");
    check(changed([](AiState& s) { s.next_flight_tick += 1; }), "next flight");
    check(changed([](AiState& s) { s.recon_flights_ordered += 1; }), "recon flights");
    check(changed([](AiState& s) { s.airfield_orders += 1; }), "airfield orders");
    check(changed([](AiState& s) { s.fuel_shipments_ordered += 1; }), "fuel shipments");
    check(changed([](AiState& s) { s.next_fuel_order_tick += 1; }), "next fuel order");
    check(changed([](AiState& s) { s.next_airfield_tick += 1; }), "next airfield");
    check(changed([](AiState& s) { s.next_paradrop_tick += 1; }), "next paradrop");
    check(changed([](AiState& s) { s.paradrops_ordered += 1; }), "paradrops");
    check(changed([](AiState& s) { s.sites_surveyed = false; }), "sites surveyed");
    check(changed([](AiState& s) { s.unknown_sites.insert(1); }), "unknown sites");
    check(changed([](AiState& s) { s.enemy_sites.clear(); }), "enemy sites");
    check(changed([](AiState& s) { s.next_wave_size += 1; }), "next wave size");
    check(changed([](AiState& s) { s.wave_growth += 1; }), "wave growth");
    check(changed([](AiState& s) { s.max_wave += 1; }), "max wave");
    check(changed([](AiState& s) { s.scenario_first_wave += 1; }), "scenario first wave");
    check(changed([](AiState& s) { s.scenario_wave_growth += 1; }), "scenario growth");
    check(changed([](AiState& s) { s.scenario_max_wave += 1; }), "scenario max wave");
    check(changed([](AiState& s) { s.waves_launched += 1; }), "waves launched");
    check(changed([](AiState& s) { s.doctrine.key = "turtle"; }), "doctrine key");
    check(changed([](AiState& s) { s.doctrine.defence_radius += at(1); }), "doctrine radius");
    check(changed([](AiState& s) { s.doctrine.attack_only_known_enemy = true; }), "doctrine flag");
    check(changed([](AiState& s) { s.difficulty.retreat_health += Amount::from_raw(100000); }), "difficulty retreat");
    check(changed([](AiState& s) { s.difficulty.orders_per_decision += 1; }), "difficulty orders");
    check(changed([](AiState& s) { s.doctrine.first_recon_flight_ticks += 1; }), "first recon flight");
    check(changed([](AiState& s) { s.doctrine.recon_flight_interval_ticks += 1; }), "recon interval");
    check(changed([](AiState& s) { s.difficulty.decision_ticks += 1; }), "decision time");
    check(changed([](AiState& s) { s.difficulty.reaction_ticks += 1; }), "reaction time");
    check(changed([](AiState& s) { s.difficulty.scout_retask_ticks += 1; }), "retask time");
    check(changed([](AiState& s) { s.home_guard.insert(4); }), "home guard");
    check(changed([](AiState& s) { s.port_squad.erase(9); }), "port squad");
    check(changed([](AiState& s) { s.port_target += 1; }), "port target");
    check(changed([](AiState& s) { s.port_repair_target += 1; }), "port repair target");
    check(changed([](AiState& s) { s.next_repair_order_tick += 1; }), "next repair order");
    check(changed([](AiState& s) { s.port_repair_orders += 1; }), "port repair orders");
    check(changed([](AiState& s) { s.sea_orders += 1; }), "sea orders");
    check(changed([](AiState& s) { s.first_seen[40] += 1; }), "first seen");
    check(changed([](AiState& s) { s.order_cursor += 1; }), "order cursor");
    check(changed([](AiState& s) { s.mixed_cursor += 1; }), "mixed cursor");
    check(changed([](AiState& s) { s.expansion_unit = 1; }), "expansion unit");
    check(changed([](AiState& s) { s.committed.erase(3); }), "committed units");
    check(changed([](AiState& s) { s.ticks_since_decision += 1; }), "decision timer");
    check(changed([](AiState& s) { s.decision_interval_ticks += 1; }), "decision interval");
    check(changed([](AiState& s) { s.objective_set = false; }), "objective flag");
    check(changed([](AiState& s) { s.objective_y += at(1); }), "objective");
    check(checked > 50, "the check really covered the whole struct");
}

TEST(the_ai_memory_is_part_of_the_full_simulation_hash) {
    Simulation a, b;
    for (Simulation* simulation : {&a, &b}) {
        simulation->start();
        test_access(*simulation).enable_ai(true);
    }
    for (int tick = 0; tick < 60; ++tick) { a.step(); b.step(); }
    check(a.full_state_hash() == b.full_state_hash(), "two identical AI matches agree");
    test_access(b).ai_manager().state().waves_launched += 1;
    check(a.full_state_hash() != b.full_state_hash(), "a change in the AI's memory changes the hash");
}
