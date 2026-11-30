// Saving and loading the whole simulation (S13). The test that matters is the continuation one:
// save at tick T, load into a fresh simulation, run both on, and the full-state hash must agree
// at every tick. Anything that is state but is missing from the bytes (or restored wrongly)
// makes the two matches drift apart, so this is what proves write_full_state is complete.
#include <stdexcept>
#include <string>
#include <vector>

#include "content/file_host_io.hpp"
#include "content/scenario_loader.hpp"
#include "mow/sim/rng.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

constexpr const char* kScenario = "data/scenarios/broken_strait/scenario.json";

// A world the way the game starts one (with its layout), then a few orders so there is something
// in production and moving when the save is taken.
void start_match(Simulation& s, bool with_layout = true) {
    content::install_file_host_io();
    ScenarioDefinition definition;
    check(content::load_scenario(kScenario, definition).empty(), "scenario loads");
    if (!with_layout) definition.layout.present = false;
    check(s.build_world(definition).empty(), "world builds");
}

void give_orders(Simulation& s) {
    const WorldSummary& world = s.world_summary();
    const auto player = static_cast<FactionId>(world.faction[0]);
    s.issue_queue_unit_command(player, UnitType::ELITE_MAIN_BATTLE_TANK, fx(-12000.0f), fx(500.0f));
    s.issue_queue_unit_command(player, UnitType::ELITE_MAIN_BATTLE_TANK, fx(-12000.0f), fx(800.0f));
    s.issue_engineer_build_command(world.engineer[0], player, 2, fx(-12500.0f), fx(3000.0f));
}

std::vector<uint8_t> state_of(const Simulation& s) {
    mow::sim::ByteWriter out;
    s.write_full_state(out);
    return out.data();
}

bool load_into(Simulation& s, const std::vector<uint8_t>& bytes) {
    if (!s.read_full_state(bytes)) throw std::runtime_error("the save did not load; it stopped at: " + s.load_error());
    return true;
}
}  // namespace

TEST(a_simulation_read_back_from_its_own_bytes_writes_the_same_bytes) {
    Simulation s;
    start_match(s);
    give_orders(s);
    for (int tick = 0; tick < 300; ++tick) s.step();
    const auto saved = state_of(s);
    Simulation loaded;
    check(load_into(loaded, saved), "a save we wrote loads");
    check(state_of(loaded) == saved, "and writes back the same bytes");
    check(loaded.full_state_hash() == s.full_state_hash() && loaded.simulation_tick() == s.simulation_tick(), "same hash and same tick");
    check(loaded.entity_count() == s.entity_count() && loaded.entity_count() > 4, "the same entities, and there are some");
}

TEST(a_loaded_simulation_continues_exactly_like_the_one_that_never_stopped) {
    Simulation s;
    start_match(s);
    give_orders(s);
    for (int tick = 0; tick < 200; ++tick) s.step();
    const auto saved = state_of(s);
    Simulation loaded;
    check(load_into(loaded, saved), "loads");
    for (int tick = 0; tick < 400; ++tick) {
        s.step();
        loaded.step();
        if (s.full_state_hash() != loaded.full_state_hash()) {
            throw std::runtime_error("the loaded match drifted from the original at tick " + std::to_string(s.simulation_tick()));
        }
    }
    check(s.simulation_tick() == 600, "ran to tick 600");
    // The match really did something between the save and the end.
    check(s.full_state_hash() != Simulation().full_state_hash(), "the match was not empty");
}

TEST(a_save_taken_at_any_point_continues_the_same_way) {
    // Several save points, so the odd ticks where the periodic refreshes (vision, contacts, the
    // safe-return caches) are mid-cycle are covered, not just the round numbers.
    Simulation s;
    start_match(s, false);
    give_orders(s);
    std::vector<std::vector<uint8_t>> saves;
    std::vector<uint64_t> hashes_from_there;
    for (int tick = 1; tick <= 330; ++tick) {
        s.step();
        if (tick % 37 == 0) saves.push_back(state_of(s));
    }
    // One uninterrupted run recorded every tick after each save point.
    for (size_t index = 0; index < saves.size(); ++index) {
        Simulation loaded;
        check(load_into(loaded, saves[index]), "loads");
        Simulation reference;
        start_match(reference, false);
        give_orders(reference);
        while (reference.simulation_tick() < loaded.simulation_tick()) reference.step();
        check(reference.full_state_hash() == loaded.full_state_hash(), "the replayed original is at the save point");
        for (int tick = 0; tick < 25; ++tick) {
            reference.step();
            loaded.step();
            check(reference.full_state_hash() == loaded.full_state_hash(), "the loaded match stays with the original");
        }
    }
}

TEST(loading_into_a_simulation_that_has_played_before_gives_the_same_result_as_into_a_new_one) {
    Simulation source;
    start_match(source, false);
    give_orders(source);
    for (int tick = 0; tick < 150; ++tick) source.step();
    const auto saved = state_of(source);

    // A different match, with the vision maps configured and plenty of leftovers.
    Simulation used;
    start_match(used, true);
    for (int tick = 0; tick < 60; ++tick) used.step();
    check(load_into(used, saved), "loads into a used simulation");
    check(state_of(used) == saved, "and nothing of the earlier match is left in it");
    for (int tick = 0; tick < 40; ++tick) {
        source.step();
        used.step();
        check(source.full_state_hash() == used.full_state_hash(), "and it plays on like the original");
    }
}

TEST(a_save_that_is_short_or_damaged_is_refused_and_changes_nothing) {
    Simulation s;
    start_match(s, false);
    give_orders(s);
    for (int tick = 0; tick < 100; ++tick) s.step();
    const auto saved = state_of(s);

    // The target is a live match, so "changes nothing" means something.
    Simulation target;
    start_match(target, true);
    for (int tick = 0; tick < 30; ++tick) target.step();
    const auto before = state_of(target);

    // Every length for the first stretch, then spread across the rest (the heightmap is most of it).
    std::vector<size_t> lengths;
    for (size_t length = 0; length < 600 && length < saved.size(); ++length) lengths.push_back(length);
    for (size_t k = 1; k < 120; ++k) lengths.push_back(saved.size() * k / 120);
    for (size_t back = 1; back <= 64; ++back) lengths.push_back(saved.size() - back);
    for (const size_t length : lengths) {
        const std::vector<uint8_t> cut(saved.begin(), saved.begin() + static_cast<std::ptrdiff_t>(length));
        check(!target.read_full_state(cut), "a truncated save is refused");
        check(!target.load_error().empty(), "and says where it stopped");
    }
    auto padded = saved;
    padded.push_back(0);
    check(!target.read_full_state(padded), "a save with bytes left over is refused");
    check(state_of(target) == before, "and the simulation is exactly as it was");

    // Damage: flip bytes at deterministic places. A flip may still be a legal value (a different
    // number), so what is required is that nothing crashes and a refusal changes nothing.
    mow::sim::Pcg32 rng(12345, 1);
    for (int trial = 0; trial < 100; ++trial) {
        auto damaged = saved;
        damaged[rng.next() % damaged.size()] ^= static_cast<uint8_t>(1u << (rng.next() % 8));
        const auto now = state_of(target);
        if (!target.read_full_state(damaged)) {
            check(state_of(target) == now, "a refused save changes nothing");
        } else {
            // (Not byte for byte: a flipped flag byte reads as true and is written as 1.) But what
            // it wrote is a save in its own right, and loading that changes nothing further.
            const auto once = state_of(target);
            check(target.read_full_state(once) && state_of(target) == once, "what a damaged save turned into loads as itself");
        }
    }
}

TEST(a_save_taken_between_a_terrain_change_and_the_next_vision_refresh_keeps_the_old_sight_lines) {
    // The vision maps hold heights sampled before the change until the next refresh, so a save in
    // that window must carry them: resampling on load would give units a view the original does
    // not have yet.
    Simulation s;
    start_match(s, false);
    for (int tick = 0; tick < 7; ++tick) s.step();   // just after a refresh, a few ticks before the next
    check(test_access(s).terrain().flatten_rect(fx(-12500.0f), fx(0.0f), fx(400.0f), fx(400.0f), fx(250.0f)), "the ground changes");
    const auto saved = state_of(s);
    Simulation loaded;
    check(load_into(loaded, saved), "loads");
    check(state_of(loaded) == saved, "and writes back the same bytes, old heights included");
    for (int tick = 0; tick < 30; ++tick) {
        s.step();
        loaded.step();
        check(s.full_state_hash() == loaded.full_state_hash(), "and sees exactly what the original sees, tick by tick");
    }
    // The old heights were really in that save (two maps of 400 x 400 floats), and are not once the
    // maps have been refreshed.
    check(saved.size() > state_of(s).size() + 1000000, "the window was real: the save carried the old heights");
}
