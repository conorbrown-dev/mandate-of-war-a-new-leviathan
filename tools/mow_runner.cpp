// mow_runner: runs the simulation with no Godot. A match is fully decided by its setup (scenario,
// map size, seed, AI settings) and the orders it is given, so this is enough to reproduce one, to
// print its hash tick by tick for comparing machines, and to save, load, record and replay.
//
//   mow_runner --scenario broken_strait --ticks 600 [--map-km 40] [--seed N]
//              [--ai-style turtle] [--ai-difficulty hard] [--no-assault]
//              [--commands orders.txt] [--hash-every 100]
//              [--save-at 300 --save-to match.mows] [--record match.mowr]
//   mow_runner --load match.mows --ticks 900 [--hash-every 100]
//   mow_runner --replay match.mowr
//   mow_runner --scenario broken_strait --content-hash [--map-km 40] [--seed N]
//
// --content-hash prints the hash of the content that match would be played from, which peers must
// agree on (content/content_hash.hpp), and runs nothing.
//
// --ticks is the tick to run up to (not how many more). Exit status: 0 done (or a replay that
// matched), 1 bad arguments or a file problem, 2 a replay that desynced.
//
// The orders file has one order per line, `<tick> <side> <order> <arguments>`, `#` starts a
// comment. The tick is the tick the order is given at (it is applied by the next one); side is 0
// for the player and 1 for the AI's side; a unit is a number or $engineer or $base (that side's).
//   move <unit> <x> <y> [spacing]       attack <unit> <target>          stop <unit>
//   queue_unit <unit type> <x> <y>      build <unit> <build type> <x> <y> [queued]
//   zone <x> <y>                        request
// Positions are metres on the map.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "content/content_hash.hpp"
#include "content/file_host_io.hpp"
#include "content/match_replay.hpp"
#include "content/save_file.hpp"
#include "edge/numbers.hpp"
#include "simulation/simulation.hpp"

namespace {

using rts::Simulation;

struct Order {
    uint32_t tick = 0;
    int side = 0;
    std::string verb;
    std::vector<std::string> args;
    int line = 0;
};

struct Options {
    std::string scenario;
    uint32_t map_km = 40;
    bool has_seed = false;
    uint64_t seed = 0;
    std::string ai_style, ai_difficulty;
    bool assault = true;
    uint32_t ticks = 0;
    bool has_ticks = false;
    std::string commands_file;
    uint32_t hash_every = 0;
    bool has_save_at = false;
    uint32_t save_at = 0;
    std::string save_to, record_to, load_from, replay_from;
    bool content_hash = false;
};

[[noreturn]] void usage(const char* problem) {
    std::fprintf(stderr, "mow_runner: %s\n", problem);
    std::fprintf(stderr,
                 "usage: mow_runner --scenario ID --ticks N [--map-km N] [--seed N] [--ai-style S] [--ai-difficulty D]\n"
                 "                  [--no-assault] [--commands FILE] [--hash-every N] [--save-at T --save-to FILE] [--record FILE]\n"
                 "       mow_runner --load FILE --ticks N [--commands FILE] [--hash-every N]\n"
                 "       mow_runner --replay FILE\n"
                 "       mow_runner --scenario ID --content-hash [--map-km N] [--seed N] [--ai-style S] [--ai-difficulty D]\n");
    std::exit(1);
}

bool number(const std::string& text, double& out) {
    char* end = nullptr;
    out = std::strtod(text.c_str(), &end);
    return !text.empty() && end && *end == '\0';
}

uint64_t whole(const char* flag, const char* text) {
    char* end = nullptr;
    const unsigned long long value = std::strtoull(text, &end, 10);
    if (!*text || !end || *end != '\0') usage((std::string(flag) + " needs a whole number").c_str());
    return value;
}

Options parse(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string flag = argv[i];
        const auto value = [&]() -> const char* {
            if (i + 1 >= argc) usage((flag + " needs a value").c_str());
            return argv[++i];
        };
        if (flag == "--scenario") o.scenario = value();
        else if (flag == "--map-km") o.map_km = static_cast<uint32_t>(whole("--map-km", value()));
        else if (flag == "--seed") { o.has_seed = true; o.seed = whole("--seed", value()); }
        else if (flag == "--ai-style") o.ai_style = value();
        else if (flag == "--ai-difficulty") o.ai_difficulty = value();
        else if (flag == "--no-assault") o.assault = false;
        else if (flag == "--ticks") { o.has_ticks = true; o.ticks = static_cast<uint32_t>(whole("--ticks", value())); }
        else if (flag == "--commands") o.commands_file = value();
        else if (flag == "--hash-every") o.hash_every = static_cast<uint32_t>(whole("--hash-every", value()));
        else if (flag == "--save-at") { o.has_save_at = true; o.save_at = static_cast<uint32_t>(whole("--save-at", value())); }
        else if (flag == "--save-to") o.save_to = value();
        else if (flag == "--record") o.record_to = value();
        else if (flag == "--load") o.load_from = value();
        else if (flag == "--replay") o.replay_from = value();
        else if (flag == "--content-hash") o.content_hash = true;
        else usage(("unknown option " + flag).c_str());
    }
    return o;
}

bool read_orders(const std::string& path, std::vector<Order>& orders, std::string& problem) {
    std::ifstream file(path);
    if (!file) {
        problem = "cannot open " + path;
        return false;
    }
    std::string text;
    int line_number = 0;
    while (std::getline(file, text)) {
        ++line_number;
        const size_t hash = text.find('#');
        if (hash != std::string::npos) text.resize(hash);
        std::istringstream words(text);
        Order order;
        order.line = line_number;
        double tick = 0, side = 0;
        std::string tick_text, side_text;
        if (!(words >> tick_text)) continue;   // blank line
        if (!(words >> side_text >> order.verb) || !number(tick_text, tick) || !number(side_text, side) || tick < 0 ||
            (side != 0 && side != 1)) {
            problem = path + ":" + std::to_string(line_number) + ": expected `<tick> <side 0|1> <order> ...`";
            return false;
        }
        order.tick = static_cast<uint32_t>(tick);
        order.side = static_cast<int>(side);
        for (std::string arg; words >> arg;) order.args.push_back(arg);
        orders.push_back(std::move(order));
    }
    std::stable_sort(orders.begin(), orders.end(), [](const Order& a, const Order& b) { return a.tick < b.tick; });
    return true;
}

// The unit an order names: a number, or $engineer or $base for that side's.
bool unit_of(const Simulation& simulation, const Order& order, const std::string& text, rts::EntityId& unit) {
    const auto& world = simulation.world_summary();
    if (text == "$engineer") unit = world.engineer[order.side];
    else if (text == "$base") unit = world.base[order.side];
    else {
        double value = 0;
        if (!number(text, value) || value < 0) return false;
        unit = static_cast<rts::EntityId>(value);
    }
    return true;
}

// Gives one order to the simulation. Returns an empty string, or why the line is wrong. An order the
// simulation then refuses (a unit that is gone, no money) is not an error here: that is the game.
std::string give(Simulation& simulation, const Order& order) {
    const auto& world = simulation.world_summary();
    if (!world.built) return "there is no world to give orders in";
    const auto faction = static_cast<rts::FactionId>(world.faction[order.side]);
    const auto& a = order.args;
    const std::string where = "line " + std::to_string(order.line) + ": ";
    double x = 0, y = 0, third = 0;
    rts::EntityId unit = 0, target = 0;
    const auto count = [&](size_t least, size_t most) { return a.size() >= least && a.size() <= most; };
    // A position or spacing as the simulation takes it. "nan", "inf" and a number beyond the range are
    // numbers to the reader of the line but no place: the file is refused.
    rts::Fixed at_x, at_y, apart = rts::Fixed::from_int(10);
    const auto metres = [](double value, rts::Fixed& out) {
        const auto exact = rts::edge::fixed_from(static_cast<float>(value));
        if (exact) out = *exact;
        return exact.has_value();
    };
    const auto place = [&](const std::string& first, const std::string& second) {
        return number(first, x) && number(second, y) && metres(x, at_x) && metres(y, at_y);
    };
    if (order.verb == "move" && count(3, 4) && unit_of(simulation, order, a[0], unit) && place(a[1], a[2]) &&
        (a.size() == 3 || (number(a[3], third) && metres(third, apart)))) {
        simulation.issue_move_commands({unit}, faction, at_x, at_y, apart);
    } else if (order.verb == "stop" && count(1, 1) && unit_of(simulation, order, a[0], unit)) {
        simulation.issue_stop_commands({unit}, faction);
    } else if (order.verb == "attack" && count(2, 2) && unit_of(simulation, order, a[0], unit) && unit_of(simulation, order, a[1], target)) {
        simulation.issue_attack_commands({unit}, faction, target);
    } else if (order.verb == "queue_unit" && count(3, 3) && number(a[0], third) && place(a[1], a[2])) {
        simulation.issue_queue_unit_command(faction, static_cast<rts::UnitType>(static_cast<int>(third)), at_x, at_y);
    } else if (order.verb == "build" && count(4, 5) && unit_of(simulation, order, a[0], unit) && number(a[1], third) && place(a[2], a[3])) {
        simulation.issue_engineer_build_command(unit, faction, static_cast<uint16_t>(third), at_x, at_y,
                                                a.size() == 5 && a[4] == "queued");
    } else if (order.verb == "zone" && count(2, 2) && place(a[0], a[1])) {
        simulation.issue_reinforcement_zone_command(faction, at_x, at_y);
    } else if (order.verb == "request" && count(0, 0)) {
        simulation.issue_reinforcement_request_command(faction);
    } else {
        return where + "cannot understand `" + order.verb + "` with " + std::to_string(a.size()) + " argument(s)";
    }
    return {};
}

void print_hash(const char* label, const Simulation& simulation) {
    std::printf("%s tick=%u hash=%016llx\n", label, simulation.simulation_tick(),
                static_cast<unsigned long long>(simulation.full_state_hash()));
}

rts::ReplaySetup setup_of(const Options& options) {
    rts::ReplaySetup setup;
    setup.scenario_id = options.scenario;
    setup.map_size_km = options.map_km;
    setup.has_seed = options.has_seed;
    setup.seed = options.seed;
    setup.ai_assault = options.assault;
    setup.ai_doctrine = options.ai_style;
    setup.ai_difficulty = options.ai_difficulty;
    return setup;
}

int content_hash_mode(const Options& options) {
    if (options.scenario.empty()) usage("--content-hash needs --scenario");
    try {
        rts::ScenarioDefinition scenario;
        if (const std::string problem = rts::content::load_match_scenario(setup_of(options), scenario); !problem.empty()) {
            std::fprintf(stderr, "mow_runner: %s\n", problem.c_str());
            return 1;
        }
        std::printf("content-hash %s\n", rts::content::to_hex(rts::content::match_content_hash(scenario)).c_str());
    } catch (const std::exception& error) {
        std::fprintf(stderr, "mow_runner: %s\n", error.what());
        return 1;
    }
    return 0;
}

int replay_mode(const Options& options) {
    rts::Replay replay;
    std::string problem = rts::content::read_replay_file(options.replay_from, replay);
    if (!problem.empty()) {
        std::fprintf(stderr, "mow_runner: %s\n", problem.c_str());
        return 1;
    }
    Simulation simulation;
    const rts::content::ReplayVerdict verdict = rts::content::play_replay(replay, simulation);
    std::printf("%s\n", verdict.message.c_str());
    print_hash("final", simulation);
    return verdict.matched ? 0 : 2;
}

}  // namespace

int main(int argc, char** argv) {
    const Options options = parse(argc, argv);
    rts::content::install_file_host_io();
    if (!options.replay_from.empty()) return replay_mode(options);
    if (options.content_hash) return content_hash_mode(options);

    if (options.load_from.empty() == options.scenario.empty()) usage("give either --scenario or --load (or --replay)");
    if (!options.has_ticks) usage("--ticks is needed");
    if (options.has_save_at != !options.save_to.empty()) usage("--save-at and --save-to go together");
    if (!options.load_from.empty() && (!options.record_to.empty())) usage("--record needs a match started here, not a loaded one");

    Simulation simulation;
    rts::ReplaySetup setup;
    if (!options.load_from.empty()) {
        const std::string problem = rts::content::read_save_file(options.load_from, simulation);
        if (!problem.empty()) {
            std::fprintf(stderr, "mow_runner: %s\n", problem.c_str());
            return 1;
        }
    } else {
        setup = setup_of(options);
        const std::string problem = rts::content::start_world(simulation, setup);
        if (!problem.empty()) {
            std::fprintf(stderr, "mow_runner: %s\n", problem.c_str());
            return 1;
        }
    }

    std::vector<Order> orders;
    if (!options.commands_file.empty()) {
        std::string problem;
        if (!read_orders(options.commands_file, orders, problem)) {
            std::fprintf(stderr, "mow_runner: %s\n", problem.c_str());
            return 1;
        }
    }
    size_t next_order = 0;
    while (next_order < orders.size() && orders[next_order].tick < simulation.simulation_tick()) ++next_order;   // already past (a loaded save)

    rts::content::ReplayRecording recording(setup);
    if (options.hash_every != 0 || options.has_ticks) print_hash("start", simulation);
    while (simulation.simulation_tick() < options.ticks) {
        while (next_order < orders.size() && orders[next_order].tick == simulation.simulation_tick()) {
            const std::string problem = give(simulation, orders[next_order]);
            if (!problem.empty()) {
                std::fprintf(stderr, "mow_runner: %s: %s\n", options.commands_file.c_str(), problem.c_str());
                return 1;
            }
            ++next_order;
        }
        simulation.step();
        recording.tick_done(simulation);
        const uint32_t tick = simulation.simulation_tick();
        if (options.hash_every != 0 && tick % options.hash_every == 0) print_hash("tick", simulation);
        if (options.has_save_at && tick == options.save_at) {
            const std::string problem = rts::content::write_save_file(options.save_to, simulation);
            if (!problem.empty()) {
                std::fprintf(stderr, "mow_runner: %s\n", problem.c_str());
                return 1;
            }
            std::printf("saved tick=%u to %s\n", tick, options.save_to.c_str());
        }
    }
    if (options.has_save_at && options.save_at > simulation.simulation_tick()) {
        std::fprintf(stderr, "mow_runner: --save-at %u is after the last tick (%u); nothing was saved\n", options.save_at, simulation.simulation_tick());
        return 1;
    }
    if (!options.record_to.empty()) {
        const std::string problem = rts::content::write_replay_file(options.record_to, recording.finish(simulation));
        if (!problem.empty()) {
            std::fprintf(stderr, "mow_runner: %s\n", problem.c_str());
            return 1;
        }
        std::printf("recorded %zu order(s) to %s\n", recording.finish(simulation).commands.size(), options.record_to.c_str());
    }
    std::printf("final tick=%u hash=%016llx entities=%zu orders_applied=%zu match_result=%d\n", simulation.simulation_tick(),
                static_cast<unsigned long long>(simulation.full_state_hash()), simulation.entity_count(),
                simulation.command_log().size(), simulation.match_result());
    return 0;
}
