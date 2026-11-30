// Legacy characterization harness (migration step S1).
//
// Runs a fixed set of scripted scenarios through the simulation and compares a
// per-tick fingerprint against a recording checked in under tests/golden/. It
// began as the proof that a structural migration step changed no gameplay, when
// the simulation was float arithmetic, so it keeps one file per platform; only
// the MSVC one is recorded, and other platforms report Skipped. The user decided
// on 2026-11-30 to keep it and record it again after the fixed-point changes.
// The cross-platform goldens are tests/scripted_golden.cpp and
// tests/skirmish_golden.cpp (one file each for every compiler and system).
//
//   rts_legacy_golden             compare against tests/golden/legacy-<platform>.txt
//   rts_legacy_golden --record    (re)write that file; only for an approved change
//   ... --file PATH               use PATH instead (a candidate recording while a Stage D slice
//                                 awaits approval; tools/golden_diff.py compares two recordings)
//
// Exit codes: 0 match, 1 mismatch or error, 77 no recording for this platform
// (CTest reports that as "Skipped", never as a pass).
#include "content/file_host_io.hpp"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/naval_vessel.hpp"
#include "simulation/simulation.hpp"
#include "content/skirmish.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {

constexpr int kSkipped = 77;
constexpr uint32_t kSampleEvery = 50;  // ticks between recorded fingerprints

const char* platform_key() {
#if defined(_MSC_VER) && defined(_WIN32)
    return "msvc-windows";
#elif defined(__APPLE__)
    return "clang-macos";
#elif defined(__clang__)
    return "clang-linux";
#elif defined(__GNUC__) && defined(__linux__)
    return "gcc-linux";
#else
    return "unknown";
#endif
}

struct Fnv {
    uint64_t h = 1469598103934665603ULL;
    void add(uint64_t v) {
        for (int i = 0; i < 8; ++i) { h ^= (v >> (i * 8)) & 255u; h *= 1099511628211ULL; }
    }
    void real(float v) { add(std::bit_cast<uint32_t>(v)); }
};

// Everything the public API exposes about entity state, in ascending id order.
uint64_t state_fingerprint(Simulation& simulation) {
    Fnv f;
    const auto state = simulation.get_state();
    f.add(state.tick_number);
    for (size_t i = 0; i < state.entity_ids.size(); ++i) {
        f.add(state.entity_ids[i]);
        f.real(fl(state.positions_x[i])); f.real(fl(state.positions_y[i]));
        f.real(fl(state.velocities_x[i])); f.real(fl(state.velocities_y[i]));
        f.real(fl(state.health_current[i])); f.real(fl(state.health_max[i]));
        f.add(state.is_dead[i]);
    }
    return f.h;
}

// One scenario's recording: sampled fingerprints, a digest of every tick, and a summary.
struct Record {
    std::vector<std::pair<uint32_t, uint64_t>> samples;
    uint64_t every_tick_digest = 0;
    uint32_t final_tick = 0;
    size_t final_entities = 0;
    int result = -9;
};

class Collector {
public:
    void tick(uint32_t tick, uint64_t fingerprint) {
        digest_.add(tick);
        digest_.add(fingerprint);
        if (tick % kSampleEvery == 0) record_.samples.emplace_back(tick, fingerprint);
    }
    Record finish(uint32_t final_tick, size_t entities, int result) {
        record_.every_tick_digest = digest_.h;
        record_.final_tick = final_tick;
        record_.final_entities = entities;
        record_.result = result;
        return record_;
    }
private:
    Record record_;
    Fnv digest_;
};

bool is_ground_combat_unit(Simulation& simulation, EntityId id, EntityId base) {
    auto& cm = test_access(simulation).component_manager();
    return id != base && cm.get_component<UnitData>(id) && !cm.get_component<Aircraft>(id) &&
           !cm.get_component<NavalVessel>(id) && cm.get_component<Faction>(id) &&
           cm.get_component<Faction>(id)->faction_id == FactionId::ELITE_PRECISION;
}

// A: the whole AI-versus-idle match on the shipped skirmish scenario, to its end.
Record scenario_ai_match() {
    Simulation simulation; Skirmish match(simulation);
    if (!match.load("godot/project/scenarios/two_landmass_skirmish.json")) throw std::runtime_error("load: " + match.error());
    Collector c;
    size_t seen = 0;
    while (match.result() == -1) {
        match.update(50);
        const auto& sums = match.checksums();
        for (; seen < sums.size(); ++seen) c.tick(static_cast<uint32_t>(seen + 1), sums[seen]);
    }
    return c.finish(simulation.simulation_tick(), simulation.entity_count(), match.result());
}

// B: AI off; the Elite ground army is ordered across the map, then onto the enemy base.
Record scenario_scripted_assault() {
    Simulation simulation; Skirmish match(simulation);
    if (!match.load("godot/project/scenarios/two_landmass_skirmish.json")) throw std::runtime_error("load: " + match.error());
    test_access(simulation).enable_ai(false);
    std::vector<EntityId> army;
    for (auto id : simulation.get_entity_list()) if (is_ground_combat_unit(simulation, id, match.base(0))) army.push_back(id);
    const float tx = fl(simulation.get_unit_x(match.base(1))), ty = fl(simulation.get_unit_y(match.base(1)));
    Collector c;
    size_t seen = 0;
    for (uint32_t t = 1; t <= 1500 && match.result() == -1; ++t) {
        if (t == 2) simulation.issue_commands(army, FactionId::ELITE_PRECISION, CommandType::MOVE, fx(tx * 0.5f), fx(ty * 0.5f));
        if (t == 600) simulation.issue_attack_commands(army, FactionId::ELITE_PRECISION, match.base(1));
        if (t == 900) simulation.issue_stop_commands(army, FactionId::ELITE_PRECISION);
        match.update(50);
        const auto& sums = match.checksums();
        for (; seen < sums.size(); ++seen) c.tick(static_cast<uint32_t>(seen + 1), sums[seen]);
    }
    return c.finish(simulation.simulation_tick(), simulation.entity_count(), match.result());
}

// C: aircraft takeoff, recovery, a stranded vessel and a paid resupply (mirrors test_skirmish).
Record scenario_logistics() {
    Simulation simulation; Skirmish match(simulation);
    if (!match.load("godot/project/scenarios/two_landmass_skirmish.json")) throw std::runtime_error("load: " + match.error());
    test_access(simulation).enable_ai(false);
    EntityId aircraft = INVALID_ENTITY, vessel = INVALID_ENTITY;
    for (auto id : simulation.get_entity_list()) {
        if (test_access(simulation).component_manager().get_component<Aircraft>(id)) aircraft = id;
        if (test_access(simulation).component_manager().get_component<NavalVessel>(id)) vessel = id;
    }
    if (aircraft == INVALID_ENTITY || vessel == INVALID_ENTITY) throw std::runtime_error("scenario lost its aircraft or vessel");
    Collector c;
    size_t seen = 0;
    for (uint32_t t = 1; t <= 700; ++t) {
        if (t == 1) simulation.issue_commands({aircraft}, FactionId::ELITE_PRECISION, CommandType::MOVE, fx(-80), fx(20));
        if (t == 62) simulation.issue_return_commands({aircraft}, FactionId::ELITE_PRECISION);
        if (t == 450) simulation.issue_return_commands({vessel}, FactionId::ELITE_PRECISION);
        match.update(50);
        const auto& sums = match.checksums();
        for (; seen < sums.size(); ++seen) c.tick(static_cast<uint32_t>(seen + 1), sums[seen]);
    }
    return c.finish(simulation.simulation_tick(), simulation.entity_count(), match.result());
}

// D: no scenario file; two mixed armies built by hand fight on the bare simulation.
Record scenario_bare_battle() {
    Simulation simulation;
    simulation.start();
    test_access(simulation).enable_ai(false);
    std::vector<EntityId> a, b;
    for (int i = 0; i < 12; ++i) {
        const int ia = test_access(simulation).create_unit_with_type(fx(-60.0f + 4.0f * (i % 4)), fx(-12.0f + 6.0f * (i / 4)),
            i % 3 == 0 ? UnitType::ELITE_LONG_RANGE_ARTILLERY : UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION);
        const int ib = test_access(simulation).create_unit_with_type(fx(60.0f - 4.0f * (i % 4)), fx(-12.0f + 6.0f * (i / 4)),
            i % 3 == 0 ? UnitType::MASS_ASSAULT_VEHICLE : UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
        if (ia < 0 || ib < 0) throw std::runtime_error("bare battle could not create its units");
        a.push_back(static_cast<EntityId>(ia)); b.push_back(static_cast<EntityId>(ib));
    }
    Collector c;
    for (uint32_t t = 1; t <= 800; ++t) {
        if (t == 1) {
            simulation.issue_commands(a, FactionId::ELITE_PRECISION, CommandType::MOVE, fx(0), fx(0));
            simulation.issue_commands(b, FactionId::MASS_WARFARE, CommandType::MOVE, fx(0), fx(0));
        }
        if (t == 200) simulation.issue_attack_commands(a, FactionId::ELITE_PRECISION, b.front());
        if (t == 220) simulation.issue_attack_commands(b, FactionId::MASS_WARFARE, a.front());
        simulation.step();
        c.tick(simulation.simulation_tick(), state_fingerprint(simulation));
    }
    return c.finish(simulation.simulation_tick(), simulation.entity_count(), -1);
}

using Recording = std::map<std::string, Record>;

Recording run_all() {
    Recording out;
    out["ai_match"] = scenario_ai_match();
    out["scripted_assault"] = scenario_scripted_assault();
    out["logistics"] = scenario_logistics();
    out["bare_battle"] = scenario_bare_battle();
    return out;
}

std::string serialize(const Recording& recording) {
    std::ostringstream out;
    out << "# Legacy characterization recording (float, " << platform_key() << ").\n"
        << "# Written by rts_legacy_golden --record. Do not edit by hand.\n";
    for (const auto& [name, r] : recording) {
        out << "scenario " << name << " final_tick=" << r.final_tick << " entities=" << r.final_entities
            << " result=" << r.result << " digest=" << std::hex << r.every_tick_digest << std::dec << "\n";
        for (const auto& [tick, hash] : r.samples) out << "  " << tick << " " << std::hex << hash << std::dec << "\n";
    }
    return out.str();
}

std::filesystem::path golden_override;

std::filesystem::path golden_path() {
    if (!golden_override.empty()) return golden_override;
    return std::filesystem::path("tests") / "golden" / (std::string("legacy-") + platform_key() + ".txt");
}

}  // namespace

int main(int argc, char** argv) {
    rts::content::install_file_host_io();
    bool record = false;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--record") record = true;
        else if (argument == "--file" && i + 1 < argc) golden_override = argv[++i];
    }
    try {
        const auto path = golden_path();
        if (!record && !std::filesystem::exists(path)) {
            std::cout << "legacy_golden: no recording for platform '" << platform_key()
                      << "' (" << path.string() << "); run with --record to create one. SKIPPED\n";
            return kSkipped;
        }
        const std::string produced = serialize(run_all());
        if (record) {
            std::filesystem::create_directories(path.parent_path());
            std::ofstream(path, std::ios::binary) << produced;
            std::cout << "legacy_golden: recorded " << path.string() << "\n";
            return 0;
        }
        std::ifstream in(path, std::ios::binary);
        const std::string expected((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto normalize = [](std::string s) { s.erase(std::remove(s.begin(), s.end(), '\r'), s.end()); return s; };
        if (normalize(expected) == normalize(produced)) {
            std::cout << "legacy_golden: MATCH (" << platform_key() << ")\n";
            return 0;
        }
        // Report the first scenario line and sample that differs.
        std::istringstream a(normalize(expected)), b(normalize(produced));
        std::string la, lb, scenario;
        int line = 0;
        while (std::getline(a, la) && std::getline(b, lb)) {
            ++line;
            if (la.rfind("scenario ", 0) == 0) scenario = la;
            if (la != lb) {
                std::cout << "legacy_golden: MISMATCH at line " << line << " in [" << scenario << "]\n  recorded: " << la
                          << "\n  produced: " << lb << "\n";
                return 1;
            }
        }
        std::cout << "legacy_golden: MISMATCH (recording and output differ in length)\n";
        return 1;
    } catch (const std::exception& error) {
        std::cerr << "legacy_golden: error: " << error.what() << "\n";
        return 1;
    }
}
