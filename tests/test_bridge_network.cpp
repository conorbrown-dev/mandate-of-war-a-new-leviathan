// A network match as the game runs one: two independent machines, each with its own Simulation
// and its own bridge core (bridge::Session), joined by a Transport. The GDExtension only
// converts arguments around exactly these calls.
#include <algorithm>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "bridge/orders.hpp"
#include "bridge/session.hpp"
#include "content/file_host_io.hpp"
#include "content/scenario_loader.hpp"
#include "mow/net/loopback.hpp"
#include "network/tcp_link.hpp"
#include "simulation/command_manager.hpp"
#include "simulation/world_setup.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;
using rts::bridge::NetPhase;
using rts::bridge::NetSettings;
using rts::bridge::Session;

namespace {

void check(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error(reason);
}

ScenarioDefinition shipped_definition() {
    content::install_file_host_io();
    ScenarioDefinition definition;
    check(content::load_scenario("data/scenarios/broken_strait/scenario.json", definition).empty(), "scenario loads");
    definition.layout.present = false;
    return definition;
}

// One end of the test's in-memory link, owned by a session as a socket would be.
class LoopbackEnd final : public mow::net::Transport {
public:
    explicit LoopbackEnd(mow::net::Transport& end) : end_(end) {}
    mow::net::LinkState state() const override { return end_.state(); }
    bool send(std::span<const std::uint8_t> message) override { return end_.send(message); }
    bool receive(std::vector<std::uint8_t>& message) override { return end_.receive(message); }
    void close() override { end_.close(); }

private:
    mow::net::Transport& end_;
};

// One machine: what the game holds.
struct Machine {
    Simulation simulation;
    Session session{simulation};
    std::map<uint32_t, uint64_t> hashes;   // the whole state after each tick

    void build(const ScenarioDefinition& definition) {
        check(WorldSetup(simulation).build(definition).empty(), "world builds");
        session.new_match();
        session.set_match_content(definition);
        session.set_visual_pack({"test.pack", 1, std::string(64, 'a')});
        simulation.set_tick_observer([this](Simulation& s) { hashes[s.simulation_tick()] = s.full_state_hash(); });
    }
    NetPhase phase() const { return session.network_status().phase; }
    std::string why() const {
        const auto status = session.network_status();
        return std::string(bridge::phase_name(status.phase)) + ": " + status.message;
    }
    uint32_t tick() const { return simulation.simulation_tick(); }
    EntityId engineer(int side) const { return simulation.world_summary().engineer[side]; }
    EntityId base(int side) const { return simulation.world_summary().base[side]; }
};

NetSettings settings_for(uint8_t player) {
    NetSettings settings;
    settings.local_player = player;
    settings.input_delay_ticks = 3;
    settings.hash_interval_ticks = 10;
    settings.silence_timeout_seconds = 2.0;
    settings.connect_timeout_seconds = 30.0;
    return settings;
}

struct LoopbackMatch {
    mow::net::LoopbackLink link;
    Machine machine[2];
    LoopbackMatch() {
        const ScenarioDefinition definition = shipped_definition();
        for (auto& m : machine) m.build(definition);
    }
    void attach(double silence_seconds = 2.0) {
        for (uint8_t side = 0; side < 2; ++side) {
            NetSettings settings = settings_for(side);
            settings.silence_timeout_seconds = silence_seconds;
            const std::string problem =
                machine[side].session.begin_network(std::make_unique<LoopbackEnd>(link.end(side)), settings);
            check(problem.empty(), "attaches: " + problem);
        }
    }
    // One frame of 50 ms on each machine. `before` is where a player's input goes.
    std::function<void(int side)> before;
    void frame() {
        for (int side = 0; side < 2; ++side) {
            if (before) before(side);
            machine[side].session.advance(0.05);
        }
        link.advance();
    }
    void run_to(uint32_t target) {
        for (int i = 0; i < 20000 && (machine[0].tick() < target || machine[1].tick() < target); ++i) frame();
        check(machine[0].tick() >= target && machine[1].tick() >= target,
              "both reach tick " + std::to_string(target) + "; " + machine[0].why() + " / " + machine[1].why());
    }
    // Lets what is in flight arrive, with no further tick.
    void settle() {
        link.advance(1000);
        for (auto& m : machine) m.session.advance(0.001);
    }
    void check_identical(uint32_t last) const {
        for (uint32_t t = 1; t <= last; ++t) {
            const auto a = machine[0].hashes.find(t), b = machine[1].hashes.find(t);
            check(a != machine[0].hashes.end() && b != machine[1].hashes.end(), "both ran tick " + std::to_string(t));
            check(a->second == b->second, "the machines differ at tick " + std::to_string(t));
        }
    }
};

// The orders one player gives at a tick, through each of the bridge's ways of giving one. Every
// one must leave the local queue empty. Returns how many were accepted for sending.
size_t give_orders(Machine& machine, int side, uint32_t tick) {
    Simulation& s = machine.simulation;
    const auto player = static_cast<uint8_t>(side);
    const auto faction = static_cast<FactionId>(side);
    const EntityId engineer = machine.engineer(side), base = machine.base(side);
    const double home_x = s.get_unit_x(base).raw() / 65536.0, home_y = s.get_unit_y(base).raw() / 65536.0;
    size_t sent = 0;
    if (tick == 10u + side) {
        const int32_t ids[] = {static_cast<int32_t>(engineer)};
        sent += machine.session.submit_command(player, static_cast<uint8_t>(CommandType::MOVE), ids, home_x + 300, home_y + 200, 0);
    }
    if (tick == 20u + side) sent += bridge::issue_move(s, {engineer}, faction, home_x - 250, home_y + 150, 4.0, false);
    if (tick == 30u + side) {
        const auto unit = side == 0 ? UnitType::ELITE_MAIN_BATTLE_TANK : UnitType::MASS_SWARM_TANK;
        sent += bridge::queue_unit(s, faction, unit, home_x + 400, home_y) ? 1 : 0;
    }
    if (tick == 40u + side) sent += s.issue_fuel_shipment_command(faction, false);
    if (tick == 50u + side) sent += s.issue_stop_commands({engineer}, faction);
    if (tick == 60u + side) {
        const auto place = bridge::resolve_structure_site(s, engineer, 0, home_x + 500, home_y + 300, 200.0);
        if (place) {
            sent += s.issue_engineer_build_command(engineer, faction, 100, place->x, place->y, false);
        }
    }
    if (tick == 90u + side) sent += bridge::queue_road(s, engineer, faction, home_x, home_y + 100, home_x + 600, home_y + 100) ? 1 : 0;
    if (tick == 120u + side) sent += bridge::issue_harvest(s, {engineer}, faction, home_x + 100, home_y);
    check(test_access(s).command_manager().local_command_count() == 0,
          "an order given in a network match waits in the session, not in this machine's queue (tick " + std::to_string(tick) + ")");
    return sent;
}

// Gives each order once, when its tick has come (a machine catching up may run two ticks in a frame).
struct Script {
    size_t next = 0;
    size_t sent = 0;
    void play(Machine& machine, int side) {
        static constexpr uint32_t kTicks[] = {10, 20, 30, 40, 50, 60, 90, 120};
        while (next < std::size(kTicks) && machine.tick() >= kTicks[next] + static_cast<uint32_t>(side)) {
            sent += give_orders(machine, side, kTicks[next] + static_cast<uint32_t>(side));
            ++next;
        }
    }
};

// What one machine's view asks for and its player never sends: none of it may touch the state.
void look_around(Machine& machine, int side) {
    Simulation& s = machine.simulation;
    const auto faction = static_cast<FactionId>(side);
    for (const EntityId id : s.get_entity_list()) {
        std::vector<std::pair<Fixed, Fixed>> route;
        (void)s.get_unit_route(id, route);
        (void)s.get_unit_waypoints(id);
        (void)s.intelligence_age_ticks(faction, id);
    }
    const EntityId engineer = machine.engineer(side);
    const double x = s.get_unit_x(engineer).raw() / 65536.0, y = s.get_unit_y(engineer).raw() / 65536.0;
    (void)bridge::resolve_structure_site(s, engineer, 2, x + 700, y + 700, 300.0);
    (void)s.engineer_build_refusal(engineer, faction, 101, s.get_unit_x(engineer), s.get_unit_y(engineer));
    (void)bridge::paradrop_refusal(s, faction, UnitType::ELITE_MAIN_BATTLE_TANK, x, y, 1);
    (void)s.intelligence_records(faction);
    (void)s.encode_orders([&] { (void)s.issue_stop_commands({engineer}, faction); });
    // What the bridge writes outside the rules state.
    s.note_fuel_supply_reason(faction, "a refusal one player was shown");
    s.record_external_action("a_view_only_note", {});
    test_access(s).match_record().set_info("viewer", std::to_string(side));
}

bool logged(const Simulation& simulation, uint8_t player, CommandType type) {
    return std::any_of(simulation.command_log().begin(), simulation.command_log().end(), [&](const InputCommand& c) {
        return c.player_id == player && c.cmd_type == static_cast<uint8_t>(type);
    });
}

}  // namespace

TEST(two_bridge_cores_play_a_scripted_network_match_with_identical_states_at_every_tick) {
    LoopbackMatch match;
    match.link.set_delay(0, [](uint64_t index, std::span<const uint8_t>) { return static_cast<uint32_t>(index % 5); });
    match.link.set_delay(1, [](uint64_t index, std::span<const uint8_t>) { return static_cast<uint32_t>((index * 3) % 7); });
    match.attach();
    check(match.machine[0].session.networked() && !match.machine[0].session.clock().set_speed(1.75) &&
          match.machine[0].session.clock().speed() == 1.0, "the speed is locked at 1");
    check(match.machine[0].simulation.intelligence_observers() == 0b011 && !match.machine[0].simulation.ai_enabled(),
          "each player keeps its own records and no AI plays a player's side");

    Script script[2];
    uint32_t looked = 0;
    match.before = [&](int side) {
        Machine& machine = match.machine[side];
        if (machine.phase() != NetPhase::Running) return;
        script[side].play(machine, side);
        if (side == 0 && machine.tick() >= looked + 25) {   // one machine only
            looked = machine.tick();
            look_around(machine, side);
        }
    };
    match.run_to(250);
    match.settle();
    match.check_identical(250);
    for (int side = 0; side < 2; ++side) {
        check(match.machine[side].phase() == NetPhase::Running, match.machine[side].why());
        check(match.machine[side].session.network_status().confirmed_tick >= 240, "the hashes were agreed");
        check(script[side].sent >= 6, "player " + std::to_string(side) + " gave " + std::to_string(script[side].sent) + " orders");
    }
    // Both players' orders ran, on both machines.
    for (const Machine& machine : match.machine) {
        for (uint8_t player = 0; player < 2; ++player) {
            for (const CommandType type : {CommandType::MOVE, CommandType::BUILD, CommandType::STOP,
                                           CommandType::ENGINEER_BUILD, CommandType::QUEUE_ROAD}) {
                check(logged(machine.simulation, player, type),
                      "player " + std::to_string(player) + " order " + std::to_string(static_cast<int>(type)) + " ran");
            }
        }
    }
    check(match.machine[0].simulation.command_log().size() == match.machine[1].simulation.command_log().size(), "the same log");
}

TEST(two_players_meet_in_a_lobby_over_tcp_and_play_the_match_it_starts_even_if_one_loads_slowly) {
    const ScenarioDefinition definition = shipped_definition();
    Machine machine[2];
    const auto port = static_cast<std::uint16_t>(43000 + std::chrono::steady_clock::now().time_since_epoch().count() % 2000);
    check(machine[0].session.host_lobby("127.0.0.1", port, "Ana", {40, 4}).empty(), "hosts");
    check(!machine[0].session.host_lobby("127.0.0.1", port, "Ana", {40, 4}).empty(), "one lobby at a time");
    check(!machine[0].session.begin_network_from_lobby(settings_for(0)).empty(), "no match before the lobby has started");
    check(machine[1].session.join_lobby("127.0.0.1", port, "Ben").empty(), "joins");
    const auto lobbies_until = [&](const std::function<bool()>& done, const std::string& what) {
        for (int i = 0; i < 4000 && !done(); ++i) {
            for (auto& m : machine) m.session.update_lobby(0.001);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(done(), what);
    };
    using mow::net::LobbyState;
    lobbies_until([&] { return machine[0].session.lobby()->state() == LobbyState::Open &&
                              machine[1].session.lobby()->state() == LobbyState::Open &&
                              machine[1].session.lobby()->has_settings(); }, "both are in the lobby");
    check(machine[1].session.lobby()->peer_name() == "Ana" && machine[1].session.lobby()->settings().input_delay_ticks == 4,
          "the joiner sees the host and its settings");
    check(machine[0].session.lobby()->set_ready(true) && machine[1].session.lobby()->set_ready(true), "both ready");
    lobbies_until([&] { return machine[0].session.lobby()->can_start(); }, "the host may start");
    check(machine[0].session.lobby()->start(), "starts");
    lobbies_until([&] { return machine[0].session.lobby()->state() == LobbyState::Started &&
                              machine[1].session.lobby()->state() == LobbyState::Started; }, "both started");

    // The host loads first. The other takes longer than any silence allowed in play.
    machine[0].build(definition);
    check(machine[0].session.lobby() != nullptr, "building the world leaves the lobby alone");
    check(machine[0].session.begin_network_from_lobby(settings_for(0)).empty(), "the host attaches");
    check(machine[0].session.lobby() == nullptr, "and the lobby is done with");
    for (int i = 0; i < 120; ++i) machine[0].session.advance(0.1);   // 12 s against a 2 s silence limit
    check(machine[0].phase() == NetPhase::Handshaking, "the host waits for a slow loader: " + machine[0].why());
    machine[1].build(definition);
    check(machine[1].session.begin_network_from_lobby(settings_for(1)).empty(), "the joiner attaches");
    for (int i = 0; i < 4000 && (machine[0].tick() < 40 || machine[1].tick() < 40); ++i) {
        for (auto& m : machine) m.session.advance(0.05);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    for (int side = 0; side < 2; ++side) {
        check(machine[side].phase() == NetPhase::Running, machine[side].why());
        check(machine[side].session.network_status().local_player == side, "each is its own side");
    }
    for (uint32_t tick = 1; tick <= 40; ++tick) {
        check(machine[0].hashes.at(tick) == machine[1].hashes.at(tick), "identical at tick " + std::to_string(tick));
    }
    for (auto& m : machine) m.session.leave_network();
}

// What a player met in the field: after eighteen minutes of play the orders from one machine to the
// other stopped arriving for twenty seconds, the other direction still flowing, and both gave up.
// The length of the wait is a choice; the two things that must hold are that a short outage does
// not end a match, and that a match that does give up says which way the messages stopped.
namespace {

struct Outage {
    LoopbackMatch match;
    bool cut = false;
    explicit Outage(double silence_seconds) {
        match.link.set_delay(1, [this](uint64_t, std::span<const uint8_t>) { return cut ? mow::net::LoopbackLink::kHold : 0u; });
        match.attach(silence_seconds);
    }
    void frames(int count) {
        for (int i = 0; i < count; ++i) match.frame();
    }
};

}  // namespace

TEST(a_twenty_second_one_way_outage_does_not_end_a_match_and_the_view_is_told_how_long_it_has_waited) {
    Outage outage(60.0);
    outage.match.run_to(60);
    outage.cut = true;          // the second player's messages stop reaching the first
    outage.frames(400);         // twenty seconds
    for (int side = 0; side < 2; ++side) {
        const auto status = outage.match.machine[side].session.network_status();
        check(status.phase == NetPhase::Running, "still running after the outage: " + outage.match.machine[side].why());
        check(status.silence_limit_seconds == 60.0, "the limit is shown");
        check(status.silent_seconds > 15.0 && status.silent_seconds < 25.0, "the wait is counted: " + std::to_string(status.silent_seconds));
    }
    // The first player is the one that heard nothing; the second ran ahead by the input delay.
    check(outage.match.machine[1].tick() >= outage.match.machine[0].tick() + 3, "the second player had run ahead");
    outage.cut = false;
    outage.match.link.release_held(1);
    outage.match.run_to(200);
    outage.match.settle();
    outage.match.check_identical(200);
    for (const Machine& machine : outage.match.machine) {
        check(machine.phase() == NetPhase::Running && machine.session.network_status().silent_seconds < 1.0, "and it goes on: " + machine.why());
    }
}

TEST(a_match_given_up_after_silence_says_how_far_each_side_had_heard_and_sent) {
    Outage outage(15.0);        // the old limit
    outage.match.run_to(60);
    outage.cut = true;
    outage.frames(400);
    const auto first = outage.match.machine[0].session.network_status();
    const auto second = outage.match.machine[1].session.network_status();
    // Whichever gives up first closes the link, so the other may say the link was lost instead.
    check(first.phase == NetPhase::TimedOut && (second.phase == NetPhase::TimedOut || second.phase == NetPhase::Disconnected),
          outage.match.machine[0].why() + " / " + outage.match.machine[1].why());
    const uint32_t stalled = outage.match.machine[0].tick();
    check(first.message.find("player 1 has not answered for 15 seconds") != std::string::npos, first.message);
    check(first.message.find("waiting at tick " + std::to_string(stalled + 1)) != std::string::npos, first.message);
    check(first.message.find("last order heard from it was for tick " + std::to_string(stalled)) != std::string::npos, first.message);
    check(first.message.find("ours had been sent through tick " + std::to_string(stalled + 3)) != std::string::npos, first.message);
    // Told the other way round, as it would be if its own limit ran out first: it had heard
    // everything the first player sent.
    Outage mirrored(15.0);
    mirrored.match.run_to(60);
    mirrored.cut = true;
    for (int i = 0; i < 400 && mirrored.match.machine[1].phase() == NetPhase::Running; ++i) {
        mirrored.match.machine[1].session.advance(0.05);   // only the second player's clock runs
    }
    const auto alone = mirrored.match.machine[1].session.network_status();
    check(alone.phase == NetPhase::TimedOut && alone.message.find("player 0 has not answered") != std::string::npos &&
          alone.message.find("last order heard from it was for tick ") != std::string::npos, alone.message);
}

TEST(an_order_for_the_other_player_or_outside_a_running_match_is_refused_and_queued_nowhere) {
    LoopbackMatch match;
    // The first machine attaches and waits: nobody has said hello.
    check(match.machine[0].session.begin_network(std::make_unique<LoopbackEnd>(match.link.end(0)), settings_for(0)).empty(), "attaches");
    Simulation& host = match.machine[0].simulation;
    check(host.issue_stop_commands({match.machine[0].engineer(0)}, FactionId::ELITE_PRECISION) == 0, "refused while handshaking");
    check(test_access(host).command_manager().local_command_count() == 0, "and not queued");
    check(match.machine[1].session.begin_network(std::make_unique<LoopbackEnd>(match.link.end(1)), settings_for(1)).empty(), "attaches");
    match.run_to(5);
    check(host.issue_stop_commands({match.machine[0].engineer(1)}, FactionId::MASS_WARFARE) == 0, "not the other player's units");
    check(host.issue_stop_commands({match.machine[0].engineer(0)}, FactionId::ELITE_PRECISION) == 1, "its own, yes");
    check(test_access(host).command_manager().local_command_count() == 0, "never into the local queue");

    // Leaving stops the world and gives orders back to a new one.
    match.machine[0].session.leave_network();
    check(!match.machine[0].session.networked() && !host.is_running(), "left, and the world stopped");
    check(match.machine[0].session.advance(0.05).ticks == 0, "no tick runs alone");
    match.machine[0].build(shipped_definition());
    check(match.machine[0].session.clock().set_speed(1.5), "speed is free again");
    check(host.issue_stop_commands({match.machine[0].engineer(0)}, FactionId::ELITE_PRECISION) == 1 &&
          test_access(host).command_manager().local_command_count() == 1, "an offline order is queued as ever");
}

TEST(a_state_that_differs_on_one_machine_is_reported_by_both_with_the_checkpoint_tick) {
    LoopbackMatch match;
    match.attach();
    match.run_to(47);
    // One machine's state alone is changed, between two checkpoints (every 10 ticks).
    Simulation& guest = match.machine[1].simulation;
    const uint32_t changed_after = guest.simulation_tick();
    check(test_access(guest).apply_damage(match.machine[1].engineer(0), Amount::from_int(1)), "damage applied on one machine");
    const uint32_t expected = (changed_after / 10 + 1) * 10;
    for (int i = 0; i < 400; ++i) match.frame();
    match.settle();
    for (int side = 0; side < 2; ++side) {
        const auto status = match.machine[side].session.network_status();
        check(status.phase == NetPhase::Desynced, match.machine[side].why());
        check(status.desync_tick == expected, "reported at tick " + std::to_string(status.desync_tick) + ", expected " +
              std::to_string(expected));
        check(status.message.find("desync at tick " + std::to_string(expected)) != std::string::npos, status.message);
    }
    const uint32_t stopped = match.machine[0].tick();
    for (int i = 0; i < 20; ++i) match.frame();
    check(match.machine[0].tick() == stopped, "a desynced match runs no further tick");
    check(match.machine[0].simulation.issue_stop_commands({match.machine[0].engineer(0)}, FactionId::ELITE_PRECISION) == 0 &&
          test_access(match.machine[0].simulation).command_manager().local_command_count() == 0, "and takes no order");
}

TEST(a_peer_with_other_content_map_visual_pack_or_settings_is_refused_with_a_message) {
    struct Case {
        const char* what;
        std::function<void(ScenarioDefinition&)> other_content;
        std::function<void(Machine&)> other_machine;
        std::function<void(NetSettings&)> other_settings;
        const char* message;
    };
    const Case cases[] = {
        {"content", [](ScenarioDefinition& d) { d.victory.hold_seconds += 1; }, {}, {}, "content hash differs"},
        {"map", [](ScenarioDefinition& d) { d.id += "_b"; }, {}, {}, "map hash differs"},
        {"visual pack", {}, [](Machine& m) { m.session.set_visual_pack({"test.pack", 2, std::string(64, 'a')}); }, {},
         "visual pack differs"},
        {"input delay", {}, {}, [](NetSettings& s) { s.input_delay_ticks = 4; }, "input delay differs"},
        {"hash interval", {}, {}, [](NetSettings& s) { s.hash_interval_ticks = 5; }, "hash interval differs"},
        {"world", {}, [](Machine& m) { check(test_access(m.simulation).apply_damage(m.engineer(0), Amount::from_int(1)), "changed"); }, {},
         "starting world differs"},
    };
    for (const Case& test : cases) {
        mow::net::LoopbackLink link;
        Machine machine[2];
        ScenarioDefinition definition = shipped_definition();
        machine[0].build(definition);
        if (test.other_content) test.other_content(definition);
        machine[1].build(definition);
        if (test.other_machine) test.other_machine(machine[1]);
        for (uint8_t side = 0; side < 2; ++side) {
            NetSettings settings = settings_for(side);
            if (side == 1 && test.other_settings) test.other_settings(settings);
            check(machine[side].session.begin_network(std::make_unique<LoopbackEnd>(link.end(side)), settings).empty(), "attaches");
        }
        for (int i = 0; i < 20; ++i) {
            for (auto& m : machine) m.session.advance(0.05);
            link.advance();
        }
        for (const Machine& m : machine) {
            check(m.phase() == NetPhase::Refused, std::string(test.what) + ": " + m.why());
            check(m.session.network_status().message.find(test.message) != std::string::npos, std::string(test.what) + ": " + m.why());
            check(m.tick() == 0, "no tick ran");
        }
    }
}

TEST(a_peer_that_goes_quiet_is_given_up_after_the_time_limit_with_the_tick_named) {
    LoopbackMatch match;
    match.attach();
    match.run_to(30);
    // Machine 1 stops: no more frames. Machine 0 goes on until it has nothing left, then waits.
    Session& host = match.machine[0].session;
    for (int i = 0; i < 10; ++i) {
        host.advance(0.05);
        match.link.advance();
    }
    const uint32_t stalled = match.machine[0].tick();
    check(match.machine[0].phase() == NetPhase::Running, "still waiting: " + match.machine[0].why());
    check(host.network_status().message.find("waiting for player 1") != std::string::npos, match.machine[0].why());
    int frames = 0;
    for (; frames < 200 && match.machine[0].phase() == NetPhase::Running; ++frames) host.advance(0.05);
    check(match.machine[0].phase() == NetPhase::TimedOut, match.machine[0].why());
    check(frames > 20 && frames <= 41, "after about two seconds of frames, not at once: " + std::to_string(frames));
    check(host.network_status().message.find("player 1 has not answered") != std::string::npos &&
          host.network_status().message.find("tick " + std::to_string(stalled + 1)) != std::string::npos, match.machine[0].why());
    check(match.machine[0].tick() == stalled, "and no tick ran without the peer");
    // The one given up learns of it from the link closing.
    match.link.advance(1000);
    for (int i = 0; i < 20 && match.machine[1].phase() == NetPhase::Running; ++i) match.machine[1].session.advance(0.05);
    check(match.machine[1].phase() == NetPhase::Disconnected, match.machine[1].why());
}

TEST(a_hitch_on_this_machine_alone_does_not_give_up_the_peer) {
    LoopbackMatch match;
    match.attach();
    match.run_to(10);
    match.machine[0].session.advance(60.0);   // a minute's stall in one frame
    match.link.advance();
    match.run_to(20);
    check(match.machine[0].phase() == NetPhase::Running, match.machine[0].why());
}

TEST(a_peer_that_never_says_hello_is_given_up) {
    LoopbackMatch match;
    check(match.machine[0].session.begin_network(std::make_unique<LoopbackEnd>(match.link.end(0)), settings_for(0)).empty(), "attaches");
    for (int i = 0; i < 100; ++i) match.machine[0].session.advance(0.05);
    check(match.machine[0].phase() == NetPhase::TimedOut, match.machine[0].why());
    check(match.machine[0].session.network_status().message.find("no hello arrived") != std::string::npos, match.machine[0].why());
    check(match.machine[0].tick() == 0, "no tick ran");
}

TEST(a_network_match_needs_a_built_world_that_has_not_run) {
    mow::net::LoopbackLink link;
    {
        Machine machine;
        machine.build(shipped_definition());
        machine.session.advance(0.05);
        check(!machine.session.begin_network(std::make_unique<LoopbackEnd>(link.end(0)), settings_for(0)).empty(), "not after a tick");
        check(!machine.session.networked(), "and nothing was attached");
    }
    {
        Simulation simulation;
        Session session(simulation);
        check(!session.begin_network(std::make_unique<LoopbackEnd>(link.end(0)), settings_for(0)).empty(), "not without a world");
    }
}

// --- Over the TCP stack, on this machine's loopback interface only. ---

namespace {

template <typename Done>
bool frames_until(Done&& done, int limit_milliseconds) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(limit_milliseconds);
    while (std::chrono::steady_clock::now() < end) {
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return done();
}

}  // namespace

TEST(two_bridge_cores_play_a_network_match_over_tcp_on_this_machine) {
    constexpr uint16_t kPort = 51241;
    const ScenarioDefinition definition = shipped_definition();
    Machine machine[2];
    for (auto& m : machine) m.build(definition);
    NetSettings settings = settings_for(0);
    settings.silence_timeout_seconds = 30.0;
    const std::string hosting = machine[0].session.host_network("127.0.0.1", kPort, settings);
    check(hosting.empty(), "loopback TCP unavailable: the transport proof was not executed: " + hosting);
    check(machine[0].phase() == NetPhase::Connecting, machine[0].why());
    for (int i = 0; i < 5; ++i) machine[0].session.advance(0.05);   // waiting for a joiner blocks nothing
    const std::string joining = machine[1].session.join_network("127.0.0.1", kPort, settings);
    check(joining.empty(), "joins: " + joining);

    Script script[2];
    const bool finished = frames_until([&] {
        for (int side = 0; side < 2; ++side) {
            Machine& m = machine[side];
            if (m.phase() == NetPhase::Running) script[side].play(m, side);
            m.session.advance(m.tick() < 150 ? 0.05 : 0.001);
        }
        return machine[0].session.network_status().confirmed_tick >= 150 &&
               machine[1].session.network_status().confirmed_tick >= 150;
    }, 120000);
    check(finished, "both reach tick 150 and agree: " + machine[0].why() + " / " + machine[1].why());
    for (uint32_t t = 1; t <= 150; ++t) {
        check(machine[0].hashes.at(t) == machine[1].hashes.at(t), "the machines differ at tick " + std::to_string(t));
    }
    for (const Machine& m : machine) {
        check(logged(m.simulation, 0, CommandType::MOVE) && logged(m.simulation, 1, CommandType::MOVE), "both players' orders ran");
    }

    machine[1].session.leave_network();
    check(frames_until([&] {
              machine[0].session.advance(0.001);
              return machine[0].phase() == NetPhase::Disconnected;
          }, 10000), "the other notices the link closing: " + machine[0].why());
}

TEST(a_tcp_connection_that_nobody_takes_or_nobody_makes_times_out_with_a_message) {
    const ScenarioDefinition definition = shipped_definition();
    {
        Machine machine;
        machine.build(definition);
        NetSettings settings = settings_for(0);
        settings.connect_timeout_seconds = 1.0;
        check(machine.session.host_network("127.0.0.1", 51242, settings).empty(), "listens");
        for (int i = 0; i < 40; ++i) machine.session.advance(0.05);
        check(machine.phase() == NetPhase::TimedOut, machine.why());
        check(machine.session.network_status().message.find("nobody joined") != std::string::npos, machine.why());
    }
    {
        Machine machine;
        machine.build(definition);
        NetSettings settings = settings_for(1);
        settings.connect_timeout_seconds = 6.0;
        // Nothing listens on this port: every attempt is refused (Windows takes about two
        // seconds to say so).
        check(machine.session.join_network("127.0.0.1", 51243, settings).empty(), "begins to connect");
        auto last = std::chrono::steady_clock::now();
        frames_until([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            const auto now = std::chrono::steady_clock::now();
            machine.session.advance(std::chrono::duration<double>(now - last).count());
            last = now;
            return machine.phase() != NetPhase::Connecting;
        }, 20000);
        check(machine.phase() == NetPhase::TimedOut, machine.why());
        check(machine.session.network_status().message.find("refused") != std::string::npos, machine.why());
        check(machine.tick() == 0, "no tick ran");
    }
    {
        Machine machine;
        machine.build(definition);
        check(!machine.session.host_network("not an address", 51244, settings_for(0)).empty(), "a bad address is refused");
        check(!machine.session.networked(), "and nothing is attached");
    }
}
