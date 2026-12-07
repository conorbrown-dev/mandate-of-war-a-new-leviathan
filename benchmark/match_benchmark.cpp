// A benchmark that plays like a real match: the shipped 40 km Broken Strait map, with fog of war, the
// scenario's AI against a second AI on the player's side, both building, ordering forces and
// fighting. The other benchmarks each isolate one workload (a packed fight, units driving, radar)
// and run without the real fog; this one is the number to compare before and after a change that
// is meant to make a whole match cheaper.
//
//   rts_match_benchmark [ticks] [seed]
//
// Defaults: up to 24,000 ticks (twenty minutes of game time at 20 ticks a second) and seed 1; it
// stops sooner when one side wins. Run it from the repository root, in a Release build.
//
// What it reports, all in milliseconds of native time (no Godot, no rendering):
//   tick     the simulation step plus the player-side AI, the work one tick of this match costs
//   sync     Simulation::full_state_hash(), which a network match takes every 20 ticks to check the
//            two computers agree; timed on those ticks only, and not counted in "tick"
// For each: average, p50, p95, p99 and maximum, then the tick for each fifth of the ticks played,
// since a match grows as it goes. It also prints the final state hash, so two builds that should play
// the same (for example with and without link-time optimization) can be compared.
//
// The match must reach what it is there for (fog on, buildings going up, forces arriving, shells
// fired), or the benchmark fails rather than timing an empty map.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <string>
#include <vector>

#include "ai/ai_doctrine.hpp"
#include "ai/ai_manager.hpp"
#include "content/file_host_io.hpp"
#include "content/match_replay.hpp"
#include "simulation/simulation.hpp"
#include "../tests/support/simulation_test_access.hpp"

using namespace rts;

namespace {

struct Summary {
    double average = 0, p50 = 0, p95 = 0, p99 = 0, max = 0;
};

Summary summarise(std::vector<double> samples) {
    Summary out;
    if (samples.empty()) return out;
    std::sort(samples.begin(), samples.end());  // total-order: plain doubles, timing only
    const auto at = [&](double share) { return samples[std::min(samples.size() - 1, static_cast<std::size_t>(share * samples.size()))]; };
    out.average = std::accumulate(samples.begin(), samples.end(), 0.0) / static_cast<double>(samples.size());
    out.p50 = at(0.50);
    out.p95 = at(0.95);
    out.p99 = at(0.99);
    out.max = samples.back();
    return out;
}

void print(const char* label, const Summary& s) {
    std::printf("%-10s avg=%.3f p50=%.3f p95=%.3f p99=%.3f max=%.3f\n", label, s.average, s.p50, s.p95, s.p99, s.max);
}

}  // namespace

int main(int argc, char** argv) {
    content::install_file_host_io();
    try {
        const int ticks = argc > 1 ? std::stoi(argv[1]) : 24000;
        const std::uint64_t seed = argc > 2 ? std::stoull(argv[2]) : 1;

        ReplaySetup setup;
        setup.scenario_id = "broken_strait";
        setup.map_size_km = 40;
        setup.has_seed = true;
        setup.seed = seed;
        Simulation simulation;
        if (const std::string problem = content::start_world(simulation, setup); !problem.empty()) {
            throw std::runtime_error("the match does not start: " + problem);
        }
        if (!simulation.vision_active()) throw std::runtime_error("the match has no fog of war");

        // The player's side is played by a second AI, as in the scripted golden's AI-against-AI match.
        const AIDoctrine* doctrine = find_ai_doctrine("swarm");
        const AIDifficulty* difficulty = find_ai_difficulty("normal");
        if (!doctrine || !difficulty) throw std::runtime_error("the AI style or difficulty is not in the data");
        AIManager player;
        player.set_player(&test_access(simulation).ai_player());
        player.set_faction_id(static_cast<FactionId>(simulation.world_summary().faction[0]));
        player.set_doctrine(*doctrine);
        player.set_difficulty(*difficulty);
        const auto m = [](int metres) { return Fixed::from_int(metres); };
        player.configure_assault(m(-19500), m(-19000), m(-5500), m(19000), 6, 4, 24);

        const std::uint64_t events_before = simulation.combat_event_cursor();
        const int entities_at_start = static_cast<int>(simulation.entity_count());
        int entities_peak = entities_at_start;
        std::vector<double> tick_ms, sync_ms;
        tick_ms.reserve(static_cast<std::size_t>(ticks));
        using clock = std::chrono::steady_clock;
        for (int tick = 0; tick < ticks && simulation.match_result() == -1; ++tick) {
            const auto start = clock::now();
            simulation.step();
            player.update();
            const double elapsed = std::chrono::duration<double, std::milli>(clock::now() - start).count();
            tick_ms.push_back(elapsed);
            entities_peak = std::max(entities_peak, static_cast<int>(simulation.entity_count()));
            if (simulation.simulation_tick() % 20 == 0) {
                const auto hash_start = clock::now();
                const std::uint64_t hash = simulation.full_state_hash();
                sync_ms.push_back(std::chrono::duration<double, std::milli>(clock::now() - hash_start).count());
                if (hash == 0) std::printf("(hash was zero)\n");  // keeps the call from being optimised away
            }
        }

        const int built = test_access(simulation).production_manager().get_construction_count();
        const bool fought = simulation.combat_event_cursor() > events_before;
        std::printf("Broken Strait 40 km, seed %llu, fog on, AI against AI\n", static_cast<unsigned long long>(seed));
        std::printf("ticks=%zu result=%d entities start=%d peak=%d end=%zu constructions=%d fighting=%s commands=%zu\n",
                    tick_ms.size(), simulation.match_result(), entities_at_start, entities_peak, simulation.entity_count(), built,
                    fought ? "yes" : "no", simulation.command_log().size());
        print("tick", summarise(tick_ms));
        print("sync", summarise(sync_ms));
        // Each fifth of the ticks played, in order: a match grows as it goes.
        for (std::size_t fifth = 0; fifth < 5; ++fifth) {
            const auto from = tick_ms.begin() + static_cast<std::ptrdiff_t>(tick_ms.size() * fifth / 5);
            const auto to = tick_ms.begin() + static_cast<std::ptrdiff_t>(tick_ms.size() * (fifth + 1) / 5);
            const std::string label = "fifth " + std::to_string(fifth + 1);
            print(label.c_str(), summarise(std::vector<double>(from, to)));
        }
        std::printf("final hash=%016llx\n", static_cast<unsigned long long>(simulation.full_state_hash()));
        if (built == 0) throw std::runtime_error("nothing was built");
        if (!fought) throw std::runtime_error("there was no fighting");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
