// The cross-platform golden for the small-theatre matches.
//
// tests/scripted_golden.cpp plays 40 km Broken Strait matches only. This one pins what those do not
// reach: the native skirmish (src/content/skirmish.cpp, its 320 m two-landmass world, its match
// controller, its airfield, naval base and paid resupply) and a bare Simulation with no scenario.
// The four matches are the ones the retired float-era recording played.
//
// Each match records two things every tick: the match's own checksum (Skirmish::checksum(), which
// native skirmish replay files are checked against; for the bare battle, a hash of the raw entity
// state) and Simulation::full_state_hash(), the hash lockstep and saves use. The checked-in file,
// tests/golden/skirmish_match.hashes, holds both every 50 ticks, a digest of both over every tick,
// and how each match ended. It must be the same on every supported compiler, optimisation level and
// operating system. A difference between two builds is a determinism bug to fix in the code.
//
//   mow_skirmish_golden                  compare with the checked-in file (the CTest)
//   mow_skirmish_golden --record         write it; only for an intended change, committed together
//                                        with the rule or data change that caused it
//   ... --file PATH                      use PATH instead of the checked-in file
//   ... --print --scenario NAME [--every N]
//                                        print one match's hashes (N=1 for every tick), to find the
//                                        exact tick two builds part; compares and writes nothing
//
// Run from the repository root. Exit status: 0 match (or recorded), 1 mismatch, missing file or
// error. Nothing is written without --record.
//
// A match that no longer reaches what it is there for (an order refused, no aircraft landing, no
// vessel resupplied, no shell fired) is an error, so the recording cannot go quietly empty.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "content/content_hash.hpp"
#include "content/file_host_io.hpp"
#include "content/match_replay.hpp"
#include "content/skirmish.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/naval_vessel.hpp"
#include "simulation/simulation.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {

constexpr const char* kDefaultPath = "tests/golden/skirmish_match.hashes";
constexpr const char* kScenario = "godot/project/scenarios/two_landmass_skirmish.json";
constexpr int kFormat = 1;

Fixed m(int metres) { return Fixed::from_int(metres); }

void require(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error("the match no longer reaches what it is there for: " + what);
}

std::string hex(std::uint64_t value) {
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(value));
    return text;
}

struct Fnv {
    std::uint64_t h = 1469598103934665603ULL;
    void add(std::uint64_t v) {
        for (int i = 0; i < 8; ++i) { h ^= (v >> (i * 8)) & 255u; h *= 1099511628211ULL; }
    }
};

// Everything the public API exposes about entity state, in ascending id order, as stored integers.
std::uint64_t entity_fingerprint(Simulation& simulation) {
    Fnv f;
    const auto state = simulation.get_state();
    const auto raw = [&](auto value) { f.add(static_cast<std::uint64_t>(value.raw())); };
    f.add(state.tick_number);
    for (std::size_t i = 0; i < state.entity_ids.size(); ++i) {
        f.add(state.entity_ids[i]);
        raw(state.positions_x[i]); raw(state.positions_y[i]);
        raw(state.velocities_x[i]); raw(state.velocities_y[i]);
        raw(state.health_current[i]); raw(state.health_max[i]);
        f.add(state.is_dead[i]);
    }
    return f.h;
}

// One line of the recording and the tick it speaks for.
struct Line {
    std::string scenario;
    std::string text;
    std::uint32_t tick = 0;
};

// One match's lines: sampled hashes, then a digest of every tick and how it ended.
class Recorder {
public:
    Recorder(std::vector<Line>& lines, std::string name, std::uint32_t every)
        : lines_(lines), name_(std::move(name)), every_(every) {
        lines_.push_back({name_, "scenario " + name_ + " every=" + std::to_string(every_), 0});
    }
    void tick(Simulation& s, std::uint32_t tick, std::uint64_t match) {
        const std::uint64_t full = s.full_state_hash();
        for (Fnv* digest : {&match_digest_, &full_digest_}) digest->add(tick);
        match_digest_.add(match);
        full_digest_.add(full);
        if (tick % every_ == 0) {
            lines_.push_back({name_, "  " + std::to_string(tick) + " match=" + hex(match) + " full=" + hex(full), tick});
        }
    }
    void finish(Simulation& s, int result) {
        const std::uint32_t tick = s.simulation_tick();
        lines_.push_back({name_, "  final tick=" + std::to_string(tick) + " entities=" + std::to_string(s.entity_count()) +
            " result=" + std::to_string(result) + " commands=" + std::to_string(s.command_log().size()) +
            " hash=" + hex(s.full_state_hash()), tick});
        lines_.push_back({name_, "  every-tick match=" + hex(match_digest_.h) + " full=" + hex(full_digest_.h), tick});
    }

private:
    std::vector<Line>& lines_;
    std::string name_;
    std::uint32_t every_;
    Fnv match_digest_, full_digest_;
};

void load(Skirmish& match) {
    if (!match.load(kScenario)) throw std::runtime_error("load: " + match.error());
}

// Advances a skirmish by one 50 ms tick and records it.
void advance(Simulation& s, Skirmish& match, Recorder& record) {
    const std::size_t before = match.checksums().size();
    match.update(50);
    if (match.checksums().size() != before + 1) throw std::runtime_error("one 50 ms update did not run one tick");
    record.tick(s, static_cast<std::uint32_t>(before + 1), match.checksums().back());
}

bool is_ground_combat_unit(Simulation& simulation, EntityId id, EntityId base) {
    auto& cm = test_access(simulation).component_manager();
    return id != base && cm.get_component<UnitData>(id) && !cm.get_component<Aircraft>(id) &&
           !cm.get_component<NavalVessel>(id) && cm.get_component<Faction>(id) &&
           cm.get_component<Faction>(id)->faction_id == FactionId::ELITE_PRECISION;
}

// A: the whole AI-versus-idle match on the shipped skirmish scenario, to its end.
void ai_match(Recorder& record) {
    Simulation simulation; Skirmish match(simulation);
    load(match);
    while (match.result() == -1) advance(simulation, match, record);
    require(test_access(simulation).production_manager().get_construction_count() > 0, "the AI produces units");
    require(!simulation.command_log().empty(), "the AI gives orders");
    record.finish(simulation, match.result());
}

// B: AI off; the Elite ground army is ordered across the map, then onto the enemy base.
void scripted_assault(Recorder& record) {
    Simulation simulation; Skirmish match(simulation);
    load(match);
    test_access(simulation).enable_ai(false);
    std::vector<EntityId> army;
    for (auto id : simulation.get_entity_list()) {
        if (is_ground_combat_unit(simulation, id, match.base(0))) army.push_back(id);
    }
    require(!army.empty(), "there is an army to order");
    const Fixed tx = simulation.get_unit_x(match.base(1)), ty = simulation.get_unit_y(match.base(1));
    const std::uint64_t events_before = simulation.combat_event_cursor();
    for (std::uint32_t t = 1; t <= 1500 && match.result() == -1; ++t) {
        if (t == 2) require(simulation.issue_commands(army, FactionId::ELITE_PRECISION, CommandType::MOVE,
                                Fixed::from_raw(tx.raw() / 2), Fixed::from_raw(ty.raw() / 2)) > 0, "the army takes a move order");
        if (t == 600) require(simulation.issue_attack_commands(army, FactionId::ELITE_PRECISION, match.base(1)) > 0,
                              "the army takes an attack order");
        if (t == 900) require(simulation.issue_stop_commands(army, FactionId::ELITE_PRECISION) > 0, "the army takes a stop order");
        advance(simulation, match, record);
    }
    require(simulation.combat_event_cursor() > events_before, "there is fighting");
    record.finish(simulation, match.result());
}

// C: aircraft takeoff and recovery, a stranded vessel and a paid resupply.
void logistics(Recorder& record) {
    Simulation simulation; Skirmish match(simulation);
    load(match);
    test_access(simulation).enable_ai(false);
    auto& components = test_access(simulation).component_manager();
    EntityId aircraft = INVALID_ENTITY, vessel = INVALID_ENTITY;
    for (auto id : simulation.get_entity_list()) {
        if (components.get_component<Aircraft>(id)) aircraft = id;
        if (components.get_component<NavalVessel>(id)) vessel = id;
    }
    require(aircraft != INVALID_ENTITY && vessel != INVALID_ENTITY, "there is an aircraft and a vessel");
    bool flew = false, landed = false, stranded = false, resupplied = false;
    for (std::uint32_t t = 1; t <= 700; ++t) {
        if (t == 1) require(simulation.issue_commands({aircraft}, FactionId::ELITE_PRECISION, CommandType::MOVE, m(-80), m(20)) == 1,
                            "the aircraft takes off");
        if (t == 62) require(simulation.issue_return_commands({aircraft}, FactionId::ELITE_PRECISION) == 1, "the aircraft is recalled");
        if (t == 450) require(simulation.issue_return_commands({vessel}, FactionId::ELITE_PRECISION) == 1, "the vessel is resupplied");
        advance(simulation, match, record);
        if (const auto* plane = components.get_component<Aircraft>(aircraft)) {
            if (plane->status == Aircraft::Status::AIRBORNE) flew = true;
            if (flew && plane->status == Aircraft::Status::ON_GROUND) landed = true;
        }
        if (const auto* boat = components.get_component<NavalVessel>(vessel)) {
            if (boat->is_stranded) stranded = true;
            if (stranded && t >= 450 && !boat->is_stranded) resupplied = true;
        }
    }
    require(flew && landed, "the aircraft flies and lands");
    require(stranded && resupplied, "the vessel strands and is resupplied");
    record.finish(simulation, match.result());
}

// D: no scenario file; two mixed armies built by hand fight on the bare simulation.
void bare_battle(Recorder& record) {
    Simulation simulation;
    simulation.start();
    test_access(simulation).enable_ai(false);
    std::vector<EntityId> a, b;
    for (int i = 0; i < 12; ++i) {
        const int ia = test_access(simulation).create_unit_with_type(m(-60 + 4 * (i % 4)), m(-12 + 6 * (i / 4)),
            i % 3 == 0 ? UnitType::ELITE_LONG_RANGE_ARTILLERY : UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION);
        const int ib = test_access(simulation).create_unit_with_type(m(60 - 4 * (i % 4)), m(-12 + 6 * (i / 4)),
            i % 3 == 0 ? UnitType::MASS_ASSAULT_VEHICLE : UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
        require(ia >= 0 && ib >= 0, "both armies can be created");
        a.push_back(static_cast<EntityId>(ia)); b.push_back(static_cast<EntityId>(ib));
    }
    bool shells = false;
    for (std::uint32_t t = 1; t <= 800; ++t) {
        if (t == 1) {
            require(simulation.issue_commands(a, FactionId::ELITE_PRECISION, CommandType::MOVE, m(0), m(0)) > 0 &&
                    simulation.issue_commands(b, FactionId::MASS_WARFARE, CommandType::MOVE, m(0), m(0)) > 0, "both armies move");
        }
        // The two attack orders are given as they always were; by then the unit named may be gone,
        // and a refusal is then part of what is pinned.
        if (t == 200) simulation.issue_attack_commands(a, FactionId::ELITE_PRECISION, b.front());
        if (t == 220) simulation.issue_attack_commands(b, FactionId::MASS_WARFARE, a.front());
        simulation.step();
        if (!simulation.projectiles().empty()) shells = true;
        record.tick(simulation, simulation.simulation_tick(), entity_fingerprint(simulation));
    }
    require(shells, "shells are fired");
    record.finish(simulation, -1);
}

struct Plan {
    const char* name;
    void (*play)(Recorder&);
};

constexpr Plan kPlans[] = {
    {"ai_match", ai_match},
    {"scripted_assault", scripted_assault},
    {"logistics", logistics},
    {"bare_battle", bare_battle},
};

// The data the matches were played on, so a data change is reported as one.
std::string data_hash() {
    ReplaySetup shipped;
    shipped.scenario_id = "broken_strait";
    ScenarioDefinition scenario;
    if (const std::string problem = content::load_match_scenario(shipped, scenario); !problem.empty()) {
        throw std::runtime_error(problem);
    }
    return content::to_hex(content::match_content_hash(scenario));
}

const char* const kHowToRecord =
    "\nThe simulation, the data or these matches changed. If two builds of the same sources disagree,\n"
    "that is a determinism bug: fix the code. If the change is intended (a rule or data change), record\n"
    "again from the repository root with\n"
    "    mow_skirmish_golden --record\n"
    "and commit tests/golden/skirmish_match.hashes TOGETHER WITH the change that caused it, saying why in\n"
    "the message. To find the exact tick two builds part, run each with\n"
    "    mow_skirmish_golden --print --scenario <name> --every 1\n"
    "and compare the output.";

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> lines;
    std::string line;
    std::istringstream in(text);
    while (std::getline(in, line)) {
        // The file is checked in with LF (.gitattributes); a CRLF copy compares the same.
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    return lines;
}

// Compares the lines from `from` on with the recording. False, after saying how, at the first
// difference.
bool compare(const std::vector<Line>& produced, std::size_t from, const std::vector<std::string>& expected) {
    for (std::size_t at = from; at < produced.size(); ++at) {
        const std::string recorded = at < expected.size() ? expected[at] : std::string("(the file ends here)");
        if (recorded == produced[at].text) continue;
        std::cout << "skirmish_golden: MISMATCH in scenario '" << produced[at].scenario << "', first differing tick "
                  << produced[at].tick << " (line " << at + 1 << " of the file)\n  recorded: " << recorded
                  << "\n  produced: " << produced[at].text << kHowToRecord << "\n";
        return false;
    }
    return true;
}

int run(int argc, char** argv) {
    bool record = false, print = false;
    std::string only;
    std::uint32_t every = 50;
    std::filesystem::path path = kDefaultPath;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--record") record = true;
        else if (argument == "--print") print = true;
        else if (argument == "--file" && i + 1 < argc) path = argv[++i];
        else if (argument == "--scenario" && i + 1 < argc) only = argv[++i];
        else if (argument == "--every" && i + 1 < argc) every = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        else {
            std::cerr << "skirmish_golden: unknown or incomplete argument " << argument << "\n";
            return 1;
        }
    }
    if ((!only.empty() || every != 50) && !print) {
        std::cerr << "skirmish_golden: --scenario and --every are for --print; the golden is always every match\n";
        return 1;
    }
    if (print && record) {
        std::cerr << "skirmish_golden: --print writes nothing; leave out --record\n";
        return 1;
    }
    if (every == 0) {
        std::cerr << "skirmish_golden: --every takes a number of ticks above zero\n";
        return 1;
    }
    content::install_file_host_io();

    std::vector<std::string> expected;
    if (!record && !print) {
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            std::cout << "skirmish_golden: there is no recording at " << path.string()
                      << " (run from the repository root). A missing golden is a failure." << kHowToRecord << "\n";
            return 1;
        }
        expected = lines_of(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
    }

    std::vector<Line> lines;
    for (const char* text : {
             "# Cross-platform golden: the native skirmish and a bare battle (tests/skirmish_golden.cpp).",
             "# One file for every compiler and system. Written by mow_skirmish_golden --record; do not edit by hand.",
             "# A new recording is committed together with the rule or data change that caused it."}) {
        lines.push_back({"(header)", text, 0});
    }
    lines.push_back({"(header)", "format " + std::to_string(kFormat), 0});
    lines.push_back({"(header: the data differs from the data the golden was recorded with)", "content-hash " + data_hash(), 0});
    if (!record && !print && !compare(lines, 0, expected)) return 1;

    bool found = false;
    for (const Plan& plan : kPlans) {
        if (!only.empty() && only != plan.name) continue;
        found = true;
        const std::size_t from = lines.size();
        Recorder recorder(lines, plan.name, every);
        plan.play(recorder);
        if (!record && !print && !compare(lines, from, expected)) return 1;
    }
    if (!found) {
        std::cerr << "skirmish_golden: no scenario called " << only << "\n";
        return 1;
    }

    std::string text;
    for (const Line& line : lines) text += line.text + "\n";
    if (print) {
        std::cout << text;
        return 0;
    }
    if (record) {
        if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << text;
        out.flush();
        if (!out) {
            std::cerr << "skirmish_golden: could not write " << path.string() << "\n";
            return 1;
        }
        std::cout << "skirmish_golden: recorded " << path.string() << " (" << lines.size() << " lines)\n";
        return 0;
    }
    if (lines.size() != expected.size()) {
        std::cout << "skirmish_golden: MISMATCH: the recording has " << expected.size() << " lines and this run produced "
                  << lines.size() << kHowToRecord << "\n";
        return 1;
    }
    std::cout << "skirmish_golden: MATCH (" << std::size(kPlans) << " matches, " << lines.size() << " lines)\n";
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << "skirmish_golden: error: " << error.what() << "\n";
        return 1;
    }
}
