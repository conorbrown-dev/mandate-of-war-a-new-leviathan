// mow_netplay: one machine of a network match with no Godot, through the bridge core the game
// uses (bridge::Session). Run it twice, one hosting and one joining:
//
//   mow_netplay --host PORT [--ticks 200]
//   mow_netplay --join PORT [--ticks 200]
//
// Both build the shipped scenario, give scripted orders for their own side and print the whole-state
// hash after every tick. This machine only: it listens on and connects to 127.0.0.1.
//
// To see each way a match stops:
//   --tamper-at T        change this machine's state alone after tick T (a desync)
//   --other-content      play from content that differs in one figure (refused)
//   --freeze-at T        stop answering after tick T, with the connection held (the peer times out)
//   --silence-seconds S  how long a quiet peer is waited for (default 15)
//   --connect-seconds S  how long the connection is waited for (default 60)
//
// Exit status: 0 both ran the ticks and agreed on every hash; 1 bad arguments; 2 desync;
// 3 refused; 4 timed out or disconnected; 5 any other failure.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include "bridge/debug_access.hpp"
#include "bridge/session.hpp"
#include "content/file_host_io.hpp"
#include "content/scenario_loader.hpp"
#include "simulation/world_setup.hpp"
#include "util/host_io.hpp"

namespace {

using rts::bridge::NetPhase;

struct Options {
    bool host = false;
    bool join = false;
    unsigned long port = 0;
    unsigned long ticks = 200;
    unsigned long tamper_at = 0;
    unsigned long freeze_at = 0;
    bool other_content = false;
    double silence_seconds = 15.0;
    double connect_seconds = 60.0;
};

[[noreturn]] void usage(const char* problem) {
    std::fprintf(stderr, "mow_netplay: %s\n", problem);
    std::fprintf(stderr,
                 "usage: mow_netplay (--host PORT | --join PORT) [--ticks N] [--tamper-at T] [--freeze-at T]\n"
                 "                   [--other-content] [--silence-seconds S] [--connect-seconds S]\n");
    std::exit(1);
}

unsigned long whole(const char* text) {
    char* end = nullptr;
    const unsigned long value = std::strtoul(text, &end, 10);
    if (!*text || !end || *end != '\0') usage("a whole number is needed");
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
        if (flag == "--host") { o.host = true; o.port = whole(value()); }
        else if (flag == "--join") { o.join = true; o.port = whole(value()); }
        else if (flag == "--ticks") o.ticks = whole(value());
        else if (flag == "--tamper-at") o.tamper_at = whole(value());
        else if (flag == "--freeze-at") o.freeze_at = whole(value());
        else if (flag == "--other-content") o.other_content = true;
        else if (flag == "--silence-seconds") o.silence_seconds = static_cast<double>(whole(value()));
        else if (flag == "--connect-seconds") o.connect_seconds = static_cast<double>(whole(value()));
        else usage(("unknown option " + flag).c_str());
    }
    if (o.host == o.join) usage("give one of --host and --join");
    if (o.port < 1 || o.port > 65535) usage("the port is not a port");
    return o;
}

// This side's scripted orders, each given once when its tick has come.
struct Script {
    unsigned next = 0;
    unsigned accepted = 0;
    void play(rts::Simulation& simulation, int side) {
        static constexpr uint32_t kTicks[] = {10, 30, 50, 70, 90};
        const uint32_t tick = simulation.simulation_tick();
        while (next < std::size(kTicks) && tick >= kTicks[next] + 3u * static_cast<uint32_t>(side)) {
            const rts::EntityId engineer = simulation.world_summary().engineer[side];
            const auto faction = static_cast<rts::FactionId>(side);
            const rts::Fixed x = simulation.get_unit_x(engineer), y = simulation.get_unit_y(engineer);
            const rts::Fixed step = rts::Fixed::from_int(150 + 40 * static_cast<int>(next));
            size_t sent = 0;
            switch (next) {
                case 0: sent = simulation.issue_move_commands({engineer}, faction, x + step, y + step, rts::Fixed::from_int(4)); break;
                case 1: sent = simulation.issue_stop_commands({engineer}, faction); break;
                case 2: sent = simulation.issue_fuel_shipment_command(faction, false); break;
                case 3: sent = simulation.issue_move_commands({engineer}, faction, x - step, y, rts::Fixed::from_int(4)); break;
                default: sent = simulation.issue_harvest_commands({engineer}, faction, x, y); break;
            }
            accepted += static_cast<unsigned>(sent);
            ++next;
        }
    }
};

int exit_status(NetPhase phase) {
    switch (phase) {
        case NetPhase::Desynced: return 2;
        case NetPhase::Refused: return 3;
        case NetPhase::TimedOut:
        case NetPhase::Disconnected: return 4;
        default: return 5;
    }
}

}  // namespace

int main(int argc, char** argv) {
    const Options options = parse(argc, argv);
    std::setvbuf(stdout, nullptr, _IOLBF, 1 << 16);
    rts::content::install_file_host_io();

    rts::ScenarioDefinition definition;
    if (const std::string problem = rts::content::load_scenario(rts::host_io().data_path("scenarios/broken_strait/scenario.json"), definition);
        !problem.empty()) {
        std::fprintf(stderr, "mow_netplay: %s\n", problem.c_str());
        return 5;
    }
    if (options.other_content) definition.victory.hold_seconds += 1;

    rts::Simulation simulation;
    rts::bridge::Session session(simulation);
    rts::WorldBuildOptions build;
    build.ai_assault = false;
    if (const std::string problem = rts::WorldSetup(simulation).build(definition, build); !problem.empty()) {
        std::fprintf(stderr, "mow_netplay: %s\n", problem.c_str());
        return 5;
    }
    session.new_match();
    session.set_match_content(definition);
    simulation.set_tick_observer([&](rts::Simulation& world) {
        if (world.simulation_tick() <= options.ticks) {
            std::printf("tick %u hash %016llx\n", world.simulation_tick(),
                        static_cast<unsigned long long>(world.full_state_hash()));
        }
    });

    rts::bridge::NetSettings settings;
    settings.silence_timeout_seconds = options.silence_seconds;
    settings.connect_timeout_seconds = options.connect_seconds;
    const auto port = static_cast<std::uint16_t>(options.port);
    const std::string problem = options.host ? session.host_network("127.0.0.1", port, settings)
                                             : session.join_network("127.0.0.1", port, settings);
    if (!problem.empty()) {
        std::fprintf(stderr, "mow_netplay: %s\n", problem.c_str());
        return 5;
    }
    std::printf("%s 127.0.0.1:%lu\n", options.host ? "hosting on" : "joining", options.port);
    std::fflush(stdout);

    const int side = options.host ? 0 : 1;
    Script script;
    bool tampered = false;
    auto last = std::chrono::steady_clock::now();
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        const auto now = std::chrono::steady_clock::now();
        const double seconds = std::chrono::duration<double>(now - last).count();
        last = now;
        const rts::bridge::NetStatus before = session.network_status();
        if (before.phase == NetPhase::Running) script.play(simulation, side);
        if (options.freeze_at != 0 && simulation.simulation_tick() >= options.freeze_at) {
            std::printf("frozen at tick %u\n", simulation.simulation_tick());
            std::fflush(stdout);
            std::this_thread::sleep_for(std::chrono::seconds(600));   // until whoever started us ends it
            return 5;
        }
        session.advance(seconds);
        if (options.tamper_at != 0 && !tampered && simulation.simulation_tick() >= options.tamper_at) {
            tampered = true;
            // A deliberate fault in this machine's world, to show the desync report.
            rts::bridge::debug_world(simulation).apply_damage(simulation.world_summary().engineer[side],
                                                              rts::Amount::from_int(1));
            std::printf("tampered after tick %u\n", simulation.simulation_tick());
        }
        const rts::bridge::NetStatus status = session.network_status();
        if (status.confirmed_tick >= options.ticks) break;
        if (status.phase != NetPhase::Connecting && status.phase != NetPhase::Handshaking && status.phase != NetPhase::Running) {
            std::printf("stopped %s: %s\n", rts::bridge::phase_name(status.phase), status.message.c_str());
            if (status.phase == NetPhase::Desynced) std::printf("desync tick %u\n", status.desync_tick);
            // Stay long enough for the other side to read what we sent last.
            std::fflush(stdout);
            std::this_thread::sleep_for(std::chrono::seconds(1));
            return exit_status(status.phase);
        }
    }
    unsigned ran[2] = {0, 0};
    for (const rts::InputCommand& command : simulation.command_log()) {
        if (command.player_id < 2) ++ran[command.player_id];
    }
    std::printf("agreed through tick %lu\nsent %u\nran player0 %u player1 %u\n", options.ticks, script.accepted, ran[0], ran[1]);
    std::fflush(stdout);
    // Read what is still coming for a moment before closing, so that closing loses nothing of ours.
    for (int i = 0; i < 100; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        session.advance(0.0001);
    }
    return 0;
}
