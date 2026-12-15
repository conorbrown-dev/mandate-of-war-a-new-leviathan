// The lockstep session (S26, net/): two or three full simulations joined by a Transport.
// What has to hold: the same state on every peer at every tick whatever the delivery times,
// an order running exactly the input delay later, a missing batch stalling and nothing else,
// a state difference reported with its tick, and a hostile or mismatched peer refused.
#include <algorithm>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include "content/file_host_io.hpp"
#include "content/scenario_loader.hpp"
#include "mow/net/lockstep.hpp"
#include "mow/net/loopback.hpp"
#include "mow/sim/rng.hpp"
#include "network/tcp_link.hpp"
#include "simulation/command_manager.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/naval_return_world.hpp"
#include "support/simulation_test_access.hpp"

using namespace mow::net;
using rts::CommandType;
using rts::EntityId;
using rts::InputCommand;
using rts::Simulation;

namespace {

void check(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error(reason);
}

void build_world(Simulation& simulation, bool ai = false) {
    rts::content::install_file_host_io();
    rts::ScenarioDefinition definition;
    check(rts::content::load_scenario("data/scenarios/broken_strait/scenario.json", definition).empty(), "scenario loads");
    definition.layout.present = false;
    check(simulation.build_world(definition).empty(), "world builds");
    test_access(simulation).enable_ai(ai);
    // Peers are players 0 and 1, which are this scenario's two factions.
    check(simulation.world_summary().faction[0] == 0 && simulation.world_summary().faction[1] == 1, "factions");
}

// Positions are whole metres here: a theatre this large sends them at one unit per metre.
InputCommand order(CommandType type, EntityId entity, uint8_t player, int x = 0, int y = 0, uint32_t extra = 0) {
    InputCommand command{};
    command.entity_id = entity;
    command.player_id = player;
    command.cmd_type = static_cast<uint8_t>(type);
    command.target_x = static_cast<int16_t>(x);
    command.target_y = static_cast<int16_t>(y);
    command.extra = extra;
    return command;
}

LockstepConfig config_for(uint8_t player, uint32_t delay, uint32_t interval) {
    LockstepConfig config;
    config.local_player = player;
    config.player_mask = 0b011;
    config.input_delay_ticks = delay;
    config.hash_interval_ticks = interval;
    config.identity.build.client_version = 1;
    return config;
}

// Notes what a session reads, so a test can see that delivery really was out of order.
class SpyTransport final : public Transport {
public:
    explicit SpyTransport(Transport& inner) : inner_(inner) {}
    LinkState state() const override { return inner_.state(); }
    bool send(std::span<const uint8_t> message) override { return inner_.send(message); }
    bool receive(std::vector<uint8_t>& message) override {
        if (!inner_.receive(message)) return false;
        Message decoded;
        if (decode(message, decoded) == DecodeError::None) {
            if (const auto* batch = std::get_if<CommandBatch>(&decoded)) batch_ticks.push_back(batch->tick);
            if (const auto* hash = std::get_if<StateHash>(&decoded)) hash_ticks.push_back(hash->tick);
        }
        return true;
    }
    void close() override { inner_.close(); }

    std::vector<uint32_t> batch_ticks;
    std::vector<uint32_t> hash_ticks;

private:
    Transport& inner_;
};

LoopbackLink::DelayPolicy uneven(std::vector<uint32_t> pattern) {
    return [pattern](uint64_t index, std::span<const uint8_t>) { return pattern[index % pattern.size()]; };
}

// Delays what `matches` accepts by `delay` and delivers the rest at once.
LoopbackLink::DelayPolicy delay_only(std::function<bool(const Message&)> matches, uint32_t delay) {
    return [matches, delay](uint64_t, std::span<const uint8_t> bytes) -> uint32_t {
        Message message;
        return decode(bytes, message) == DecodeError::None && matches(message) ? delay : 0u;
    };
}

struct Pair {
    LoopbackLink link;
    std::unique_ptr<SpyTransport> spy[2];
    std::unique_ptr<Simulation> sim[2];
    std::unique_ptr<LockstepSession> session[2];
    std::map<uint32_t, uint64_t> hashes[2];  // full state hash after each tick, per peer
    int waits[2] = {0, 0};
    int scripted_through[2] = {-1, -1};
    // Called once per peer per tick, before the first advance() at that tick: where a player's input goes.
    std::function<void(int side, uint32_t tick)> script;

    explicit Pair(uint32_t delay = 3, uint32_t interval = 5, bool ai = false) {
        for (int side = 0; side < 2; ++side) {
            sim[side] = std::make_unique<Simulation>();
            build_world(*sim[side], ai);
            spy[side] = std::make_unique<SpyTransport>(link.end(side));
            session[side] = std::make_unique<LockstepSession>(*sim[side], config_for(static_cast<uint8_t>(side), delay, interval));
            check(session[side]->add_peer(static_cast<uint8_t>(1 - side), *spy[side]), "peer added");
        }
    }
    void start() {
        for (auto& s : session) check(s->start(), "session starts: " + s->failure_reason());
    }
    EntityId engineer(int side) const { return sim[0]->world_summary().engineer[side]; }
    EntityId base(int side) const { return sim[0]->world_summary().base[side]; }
    uint32_t tick(int side) const { return sim[side]->simulation_tick(); }

    AdvanceResult advance(int side) {
        if (script && session[side]->state() == SessionState::Running && scripted_through[side] < static_cast<int>(tick(side))) {
            scripted_through[side] = static_cast<int>(tick(side));
            script(side, tick(side));
        }
        const AdvanceResult result = session[side]->advance();
        if (result == AdvanceResult::Advanced) hashes[side][tick(side)] = sim[side]->full_state_hash();
        if (result == AdvanceResult::Waiting) ++waits[side];
        return result;
    }
    // One round gives each peer one chance to run a tick, then time moves on. A peer already
    // at `target` runs no further but still reads what arrives.
    void round(uint32_t target = 0xFFFFFFFFu) {
        for (int side = 0; side < 2; ++side) {
            if (tick(side) < target) advance(side);
            else session[side]->poll();
        }
        link.advance();
    }
    void rounds(int count, uint32_t target = 0xFFFFFFFFu) {
        for (int i = 0; i < count; ++i) round(target);
    }
    void run_to(uint32_t target) {
        for (int i = 0; i < 20000 && (tick(0) < target || tick(1) < target); ++i) round(target);
        check(tick(0) == target && tick(1) == target,
              "both reach tick " + std::to_string(target) + ", got " + std::to_string(tick(0)) + " and " +
                  std::to_string(tick(1)) + "; " + session[0]->failure_reason() + " / " + session[1]->failure_reason());
    }
    // Lets everything in flight arrive.
    void settle() {
        link.advance(1000);
        for (auto& s : session) s->poll();
    }
    void check_identical_every_tick(uint32_t last) const {
        for (uint32_t t = 1; t <= last; ++t) {
            const auto a = hashes[0].find(t), b = hashes[1].find(t);
            check(a != hashes[0].end() && b != hashes[1].end(), "both ran tick " + std::to_string(t));
            check(a->second == b->second, "the peers differ at tick " + std::to_string(t));
        }
    }
};

bool same_commands(const std::vector<InputCommand>& a, const std::vector<InputCommand>& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const InputCommand& x, const InputCommand& y) {
        return x.tick_id == y.tick_id && x.entity_id == y.entity_id && x.player_id == y.player_id &&
               x.cmd_type == y.cmd_type && x.target_x == y.target_x && x.target_y == y.target_y && x.extra == y.extra;
    });
}

bool logged(const Simulation& simulation, EntityId entity, uint8_t player, uint32_t tick) {
    return std::any_of(simulation.command_log().begin(), simulation.command_log().end(), [&](const InputCommand& c) {
        return c.entity_id == entity && c.player_id == player && c.tick_id == tick;
    });
}

}  // namespace

TEST(lockstep_two_matches_with_orders_from_both_players_stay_identical_over_uneven_delivery) {
    constexpr uint32_t kDelay = 3, kLast = 400;
    Pair pair(kDelay, 5);
    pair.link.set_delay(0, uneven({0, 9, 2, 0, 14, 1, 5, 3, 11, 0}));
    pair.link.set_delay(1, uneven({6, 0, 0, 12, 1, 0, 8, 2}));

    // tick -> per player, the orders the session said would run then.
    std::map<uint32_t, std::array<std::vector<InputCommand>, 2>> scheduled;
    const auto give = [&](int side, std::vector<InputCommand> commands, uint32_t now) {
        const uint32_t runs_at = pair.session[side]->submit(commands);
        check(runs_at == now + kDelay, "an order given at a fresh tick runs the input delay later");
        for (InputCommand command : commands) {
            command.tick_id = runs_at;
            scheduled[runs_at][static_cast<size_t>(side)].push_back(command);
        }
    };
    pair.script = [&](int side, uint32_t tick) {
        const auto player = static_cast<uint8_t>(side);
        const int home_x = side == 0 ? -12500 : -15000, home_y = side == 0 ? 0 : -6500;
        if (tick % 37 == static_cast<uint32_t>(10 + side * 4)) {
            const int step = static_cast<int>(tick);
            give(side, {order(CommandType::MOVE, pair.engineer(side), player, home_x + 300 + step, home_y + 400 - step)}, tick);
        }
        if (tick == 90u + side) {
            give(side, {order(CommandType::MOVE, pair.engineer(side), player, home_x - 500, home_y - 300, Simulation::MOVE_QUEUE_FLAG)}, tick);
        }
        if (tick == 55u + side * 3) {
            const auto unit = side == 0 ? rts::UnitType::ELITE_MAIN_BATTLE_TANK : rts::UnitType::MASS_SWARM_TANK;
            give(side, {order(CommandType::QUEUE_UNIT, pair.base(side), player, home_x + 400, home_y, static_cast<uint32_t>(unit))}, tick);
        }
        if (tick == 200u + side * 7) give(side, {order(CommandType::STOP, pair.engineer(side), player)}, tick);
        // Both players on the same tick, so the order their batches are applied in matters.
        if (tick % 61 == 30) give(side, {order(CommandType::MOVE, pair.engineer(side), player, home_x - 200, home_y + static_cast<int>(tick))}, tick);
        // Orders the simulation must refuse, alike on both peers: another player's unit, a unit
        // that does not exist, and a command type that does not exist.
        if (side == 1 && tick == 120) {
            give(1, {order(CommandType::STOP, pair.engineer(0), 1), order(CommandType::MOVE, 0xFFFFFFF0u, 1, 5, 5),
                     order(static_cast<CommandType>(200), pair.engineer(1), 1),
                     order(CommandType::ATTACK, pair.engineer(1), 1, 0, 0, 0xFFFFFFFFu)}, tick);
        }
    };
    pair.start();
    const auto start_x = fl(pair.sim[1]->get_unit_x(pair.engineer(0)));
    pair.run_to(kLast);
    pair.settle();

    pair.check_identical_every_tick(kLast);
    for (int side = 0; side < 2; ++side) {
        check(pair.session[side]->state() == SessionState::Running, "still running: " + pair.session[side]->failure_reason());
        check(!pair.session[side]->take_desync_report(), "no desync");
        check(pair.session[side]->confirmed_tick() == kLast, "every checkpoint was agreed");
        check(pair.waits[side] > 0, "the delays did stall this peer at times");
        check(!std::is_sorted(pair.spy[side]->batch_ticks.begin(), pair.spy[side]->batch_ticks.end()),
              "and its batches did arrive out of order");
        check(pair.spy[side]->batch_ticks.size() >= kLast, "one batch for every tick, orders or not");
    }
    // The orders really happened, at the ticks promised, on both peers.
    check(same_commands(pair.sim[0]->command_log(), pair.sim[1]->command_log()), "both ran the same orders");
    check(logged(*pair.sim[1], pair.engineer(0), 0, 10 + kDelay), "player 0's first move ran on player 1's machine");
    check(logged(*pair.sim[0], pair.engineer(1), 1, 14 + kDelay), "player 1's first move ran on player 0's machine");
    check(logged(*pair.sim[0], pair.base(1), 1, 58 + kDelay), "and a production order");
    check(!logged(*pair.sim[0], pair.engineer(0), 1, 120 + kDelay) && !logged(*pair.sim[0], 0xFFFFFFF0u, 1, 120 + kDelay),
          "orders for what a player does not own are refused");
    check(!(fl(pair.sim[1]->get_unit_x(pair.engineer(0))) == start_x), "units moved");

    // The same orders put straight into a lone simulation at those ticks give the same states,
    // so lockstep adds nothing but the delay.
    Simulation alone;
    build_world(alone);
    for (uint32_t t = 1; t <= kLast; ++t) {
        for (const auto& commands : scheduled[t]) {
            if (!commands.empty()) check(test_access(alone).command_manager().inject_local_commands(commands), "queued");
        }
        alone.step();
        check(alone.full_state_hash() == pair.hashes[0].at(t), "a lone simulation differs at tick " + std::to_string(t));
    }
}

// A ship's return is checked by the machine of the player who gives it, and by no other: by the
// view before it offers the order, and by the issuer before the order is sent (or not sent).
TEST(lockstep_a_ships_return_checked_on_one_machine_does_not_desync) {
    Pair pair(3, 1);
    rts::test::ReturnShips ships;
    for (auto& sim : pair.sim) ships = rts::test::add_return_ships(*sim);
    Simulation& giving = *pair.sim[0];
    giving.set_order_sink([&](const std::vector<InputCommand>& commands) { return pair.session[0]->submit(commands) != 0; });
    const auto side = static_cast<rts::FactionId>(0);
    size_t sent = 0;
    pair.script = [&](int peer, uint32_t tick) {
        if (peer != 0) return;
        if (tick == 10) {
            InputCommand asked = order(CommandType::RETURN, ships.far_out[0], 0);
            asked.tick_id = tick + 1;
            check(!giving.validate_command(asked, tick + 1), "the far boat's return is refused");
        }
        if (tick == 20) check(giving.issue_return_commands({ships.far_out[0]}, side) == 0, "a refused order is not sent");
        if (tick == 30) sent += giving.issue_return_commands({ships.at_base[0]}, side);
    };
    pair.start();
    pair.run_to(50);
    pair.settle();
    for (int peer = 0; peer < 2; ++peer) {
        check(pair.session[peer]->state() == SessionState::Running, "still running: " + pair.session[peer]->failure_reason());
        check(!pair.session[peer]->take_desync_report(), "no desync");
    }
    pair.check_identical_every_tick(50);
    check(sent == 1 && logged(*pair.sim[1], ships.at_base[0], 0, 33), "the docked boat's return ran on the other machine too");
    check(pair.sim[1]->logistics_state().facility_lookup_cache.size() == 1, "and each remembers the lookup it made then");
}

TEST(lockstep_stays_identical_with_the_ai_sharing_the_command_queue) {
    Pair pair(2, 10, /*ai=*/true);
    pair.link.set_delay(0, uneven({3, 0, 1}));
    pair.link.set_delay(1, uneven({0, 4}));
    pair.script = [&](int side, uint32_t tick) {
        if (side == 0 && tick % 50 == 5) {
            const InputCommand move = order(CommandType::MOVE, pair.engineer(0), 0, -12200, static_cast<int>(tick));
            check(pair.session[0]->submit({&move, 1}) != 0, "submitted");
        }
    };
    pair.start();
    pair.run_to(300);
    pair.settle();
    pair.check_identical_every_tick(300);
    check(pair.session[0]->confirmed_tick() == 300 && pair.session[1]->confirmed_tick() == 300, "agreed to the end");
    const auto& log = pair.sim[0]->command_log();
    check(std::any_of(log.begin(), log.end(), [](const InputCommand& c) { return c.player_id == 1; }),
          "the AI gave orders of its own, which were never sent anywhere");
}

TEST(lockstep_three_players_in_a_mesh_stay_identical) {
    LoopbackLink links[3];  // 0-1, 0-2, 1-2
    links[0].set_delay(0, uneven({2, 0, 5}));
    links[1].set_delay(1, uneven({7, 1}));
    links[2].set_delay(0, uneven({0, 3}));
    std::unique_ptr<Simulation> sim[3];
    std::unique_ptr<LockstepSession> session[3];
    for (uint8_t p = 0; p < 3; ++p) {
        sim[p] = std::make_unique<Simulation>();
        build_world(*sim[p]);
        LockstepConfig config = config_for(p, 3, 5);
        config.player_mask = 0b111;
        session[p] = std::make_unique<LockstepSession>(*sim[p], config);
    }
    check(session[0]->add_peer(2, links[1].end(0)) && session[0]->add_peer(1, links[0].end(0)), "0");
    check(session[1]->add_peer(0, links[0].end(1)) && session[1]->add_peer(2, links[2].end(0)), "1");
    check(session[2]->add_peer(0, links[1].end(1)) && session[2]->add_peer(1, links[2].end(1)), "2");
    for (auto& s : session) check(s->start(), "starts");
    const EntityId engineers[2] = {sim[0]->world_summary().engineer[0], sim[0]->world_summary().engineer[1]};
    std::map<uint32_t, uint64_t> hashes[3];
    bool ordered[2] = {false, false};
    for (int i = 0; i < 4000; ++i) {
        for (int p = 0; p < 3; ++p) {
            if (p < 2 && !ordered[p] && session[p]->state() == SessionState::Running) {
                const InputCommand move = order(CommandType::MOVE, engineers[p], static_cast<uint8_t>(p), p == 0 ? -12100 : -14700, p == 0 ? 200 : -6200);
                ordered[p] = session[p]->submit({&move, 1}) != 0;
            }
            if (sim[p]->simulation_tick() >= 100) session[p]->poll();
            else if (session[p]->advance() == AdvanceResult::Advanced) hashes[p][sim[p]->simulation_tick()] = sim[p]->full_state_hash();
        }
        for (auto& link : links) link.advance();
    }
    for (int p = 0; p < 3; ++p) {
        check(session[p]->state() == SessionState::Running, session[p]->failure_reason());
        check(hashes[p].size() == 100 && hashes[p] == hashes[0], "peer " + std::to_string(p) + " matches at every tick");
        check(session[p]->confirmed_tick() == 100, "agreed to the end");
    }
    check(sim[2]->command_log().size() == 2, "both orders reached the third player");
    // Three players share the queue's 8192 places: 2730 each.
    check(session[0]->max_commands_per_batch() == 2730, "a third of the queue each");
    const std::vector<InputCommand> too_many(2731, order(CommandType::STOP, engineers[0], 0));
    check(session[0]->submit(too_many) == 0 && session[0]->submit(std::span(too_many).first(2730)) != 0, "and no more");
}

TEST(lockstep_an_order_runs_exactly_the_input_delay_later_on_every_peer) {
    constexpr uint32_t kDelay = 6;
    Pair pair(kDelay, 10);
    pair.start();
    pair.run_to(20);
    const EntityId engineer = pair.engineer(0);
    check(fl(pair.sim[0]->get_unit_waypoints(engineer)).empty(), "no order yet");
    const InputCommand move = order(CommandType::MOVE, engineer, 0, -12000, 600);
    check(pair.session[0]->submit({&move, 1}) == 20 + kDelay, "promised for tick 26");
    for (uint32_t t = 21; t <= 20 + kDelay; ++t) {
        pair.run_to(t);
        for (int side = 0; side < 2; ++side) {
            check(fl(pair.sim[side]->get_unit_waypoints(engineer)).empty() == (t < 20 + kDelay),
                  "peer " + std::to_string(side) + " at tick " + std::to_string(t));
        }
    }
    check(logged(*pair.sim[0], engineer, 0, 20 + kDelay) && logged(*pair.sim[1], engineer, 0, 20 + kDelay), "logged at tick 26");
    pair.check_identical_every_tick(20 + kDelay);

    // While a peer is stalled its batch for this tick has already gone, so a new order
    // goes one tick later, and the session says so.
    pair.run_to(40);
    for (int i = 0; i < 50; ++i) pair.advance(0);
    const uint32_t stalled_at = pair.tick(0);
    check(stalled_at == 39 + kDelay, "it runs only as far as the other peer's batches reach");
    check(pair.advance(0) == AdvanceResult::Waiting && pair.session[0]->waiting_for() == 0b010, "waiting for player 1");
    const InputCommand stop = order(CommandType::STOP, engineer, 0);
    const uint32_t runs_at = pair.session[0]->submit({&stop, 1});
    check(runs_at == stalled_at + kDelay + 1, "promised one tick later than from a fresh tick");
    pair.run_to(60);
    check(logged(*pair.sim[1], engineer, 0, runs_at), "and that is when it ran");
    pair.check_identical_every_tick(60);
}

TEST(lockstep_a_missing_batch_stalls_every_peer_and_nothing_diverges) {
    Pair pair(3, 5);
    pair.link.set_delay(0, delay_only([](const Message& m) {
        const auto* batch = std::get_if<CommandBatch>(&m);
        return batch && batch->tick == 30;
    }, LoopbackLink::kHold));
    pair.start();
    pair.rounds(300);
    check(pair.tick(1) == 29, "the peer without the batch for tick 30 stops at 29, got " + std::to_string(pair.tick(1)));
    check(pair.tick(0) == 32, "the other runs only while it has the stalled peer's batches, got " + std::to_string(pair.tick(0)));
    const uint64_t frozen = pair.sim[1]->full_state_hash();
    for (int i = 0; i < 100; ++i) {
        check(pair.advance(1) == AdvanceResult::Waiting && pair.advance(0) == AdvanceResult::Waiting, "both wait");
        pair.link.advance(100);
    }
    check(pair.session[1]->waiting_for() == 0b001 && pair.session[0]->waiting_for() == 0b010, "and each says for whom");
    check(pair.tick(1) == 29 && pair.sim[1]->full_state_hash() == frozen, "nothing ran while waiting");
    check(pair.session[0]->state() == SessionState::Running && pair.session[1]->state() == SessionState::Running, "a stall is not a failure");
    pair.link.release_held(0);
    pair.run_to(60);
    pair.check_identical_every_tick(60);
}

TEST(lockstep_peers_stop_when_too_many_checkpoints_go_unanswered) {
    Pair pair(3, 2);
    pair.link.set_delay(1, delay_only([](const Message& m) { return std::holds_alternative<StateHash>(m); }, LoopbackLink::kHold));
    pair.start();
    pair.rounds(300);
    check(pair.tick(0) == 2 * kMaxUnconfirmedCheckpoints, "stops with the limit of checkpoints open, got " + std::to_string(pair.tick(0)));
    check(pair.session[0]->waiting_for() == 0b010 && pair.session[0]->confirmed_tick() == 0, "waiting for player 1's hashes");
    pair.link.set_delay(1, {});
    pair.link.release_held(1);
    pair.run_to(60);
    pair.settle();
    check(pair.session[0]->confirmed_tick() == 60, "caught up");
    pair.check_identical_every_tick(60);
}

TEST(lockstep_a_corrupted_state_is_reported_once_with_its_tick_and_stops_the_match) {
    Pair pair(3, 1);
    pair.start();
    pair.run_to(100);
    pair.settle();
    check(pair.session[0]->confirmed_tick() == 100 && pair.session[1]->confirmed_tick() == 100, "agreed up to tick 100");
    test_access(*pair.sim[1]).destroy_unit(pair.engineer(0));  // one peer's world is now wrong
    pair.rounds(200);

    DesyncReport report[2];
    for (int side = 0; side < 2; ++side) {
        LockstepSession& session = *pair.session[side];
        check(session.state() == SessionState::Desynced, "peer " + std::to_string(side) + " knows: " + session.failure_reason());
        const auto first = session.take_desync_report();
        check(first.has_value(), "a report");
        report[side] = *first;
        check(!session.take_desync_report().has_value(), "delivered once");
        check(session.failure_reason().find("desync at tick 101") != std::string::npos, session.failure_reason());
        check(report[side].tick == 101, "the first tick that differs, got " + std::to_string(report[side].tick));
        check(report[side].local_player == side && report[side].remote_player == 1 - side, "who");
        check(report[side].local_hash == pair.hashes[side].at(101) && report[side].remote_hash == pair.hashes[1 - side].at(101), "the hashes");
        const uint32_t stopped_at = pair.tick(side);
        for (int i = 0; i < 20; ++i) check(pair.advance(side) == AdvanceResult::Stopped, "no more ticks");
        check(pair.tick(side) == stopped_at, "the simulation does not move again");
        const InputCommand stop = order(CommandType::STOP, pair.engineer(side), static_cast<uint8_t>(side));
        check(session.submit({&stop, 1}) == 0, "and takes no orders");
    }
    check(report[0].local_hash != report[0].remote_hash && report[0].local_hash == report[1].remote_hash, "they agree they disagree");
}

TEST(lockstep_a_desync_is_named_at_the_first_checkpoint_after_it) {
    Pair pair(4, 20);
    pair.link.set_delay(0, uneven({0, 7, 2}));
    pair.link.set_delay(1, uneven({5, 0}));
    pair.start();
    pair.run_to(105);
    test_access(*pair.sim[0]).set_unit_cap_per_player(pair.sim[0]->unit_cap_per_player() - 1);  // part of the state, changes nothing visible
    pair.rounds(2000);
    for (int side = 0; side < 2; ++side) {
        const auto report = pair.session[side]->take_desync_report();
        check(report && report->tick == 120, "reported at checkpoint 120");
        check(pair.session[side]->confirmed_tick() == 100, "100 was the last agreed");
    }
}

TEST(lockstep_checkpoints_are_compared_in_order_even_when_hashes_arrive_out_of_order) {
    Pair pair(3, 1);
    const auto is_hash = [](const Message& m) { return std::holds_alternative<StateHash>(m); };
    // Player 1's hash for tick 101 is held back; later ones arrive. Player 0's hashes are slow,
    // so player 1 runs a few ticks past 101 before it notices anything.
    pair.link.set_delay(1, delay_only([](const Message& m) {
        const auto* hash = std::get_if<StateHash>(&m);
        return hash && hash->tick == 101;
    }, LoopbackLink::kHold));
    pair.start();
    pair.run_to(100);
    pair.settle();
    pair.link.set_delay(0, delay_only(is_hash, 6));
    test_access(*pair.sim[1]).destroy_unit(pair.engineer(0));
    pair.rounds(100);
    const auto& seen = pair.spy[0]->hash_ticks;
    check(std::find_if(seen.begin(), seen.end(), [](uint32_t t) { return t > 101; }) != seen.end(), "later hashes did arrive");
    check(pair.session[0]->state() == SessionState::Running, "but nothing is said until tick 101 can be compared");
    check(pair.session[0]->confirmed_tick() == 100, "nothing past it is confirmed");
    pair.link.release_held(1);
    pair.rounds(5);
    const auto report = pair.session[0]->take_desync_report();
    check(report && report->tick == 101, "then the first differing tick is named");
}

TEST(lockstep_a_mismatched_handshake_is_refused_before_any_tick_runs) {
    struct Case {
        const char* name;
        std::function<void(LockstepConfig&)> config;  // applied to player 1
        std::function<void(Simulation&)> world;       // applied to player 1
        const char* expected;                         // in both reasons
    };
    const auto no_config = [](LockstepConfig&) {};
    const auto no_world = [](Simulation&) {};
    const std::vector<Case> cases = {
        {"game version", [](LockstepConfig& c) { c.identity.build.client_version = 2; }, no_world, "game version differs"},
        {"content version", [](LockstepConfig& c) { c.identity.build.content_version_minor = 1; }, no_world, "content version differs"},
        {"content hash", [](LockstepConfig& c) { c.identity.content_hash[31] = 1; }, no_world, "content hash differs"},
        {"map hash", [](LockstepConfig& c) { c.identity.build.map_hash[0] = 1; }, no_world, "map hash differs"},
        {"visual pack", [](LockstepConfig& c) { c.identity.build.visual_pack_version = 1; }, no_world, "visual pack differs"},
        {"input delay", [](LockstepConfig& c) { c.input_delay_ticks = 4; }, no_world, "input delay differs"},
        {"hash interval", [](LockstepConfig& c) { c.hash_interval_ticks = 6; }, no_world, "hash interval differs"},
        {"world", no_config, [](Simulation& s) { test_access(s).set_unit_cap_per_player(7); }, "starting world differs"},
        {"a setting in the state", no_config, [](Simulation& s) { test_access(s).enable_ai(true); }, "starting world differs"},
        {"starting tick", no_config, [](Simulation& s) { s.step(); }, "starting tick differs"},
    };
    for (const Case& test : cases) {
        LoopbackLink link;
        std::unique_ptr<Simulation> sim[2];
        std::unique_ptr<LockstepSession> session[2];
        for (int side = 0; side < 2; ++side) {
            sim[side] = std::make_unique<Simulation>();
            build_world(*sim[side]);
            LockstepConfig config = config_for(static_cast<uint8_t>(side), 3, 5);
            if (side == 1) {
                test.config(config);
                test.world(*sim[side]);
            }
            session[side] = std::make_unique<LockstepSession>(*sim[side], config);
            check(session[side]->add_peer(static_cast<uint8_t>(1 - side), link.end(side)) && session[side]->start(), test.name);
        }
        const uint32_t ticks[2] = {sim[0]->simulation_tick(), sim[1]->simulation_tick()};
        for (int i = 0; i < 20; ++i) {
            session[0]->advance();
            session[1]->advance();
            link.advance();
        }
        for (int side = 0; side < 2; ++side) {
            check(session[side]->state() == SessionState::Refused, std::string(test.name) + " is refused: " + session[side]->failure_reason());
            check(session[side]->failure_reason().find(test.expected) != std::string::npos,
                  std::string(test.name) + " says why: " + session[side]->failure_reason());
            check(session[side]->advance() == AdvanceResult::Stopped && sim[side]->simulation_tick() == ticks[side],
                  std::string(test.name) + " runs nothing");
        }
    }
}

TEST(lockstep_matching_identities_including_a_visual_pack_are_accepted) {
    LoopbackLink link;
    std::unique_ptr<Simulation> sim[2];
    std::unique_ptr<LockstepSession> session[2];
    for (int side = 0; side < 2; ++side) {
        sim[side] = std::make_unique<Simulation>();
        build_world(*sim[side]);
        LockstepConfig config = config_for(static_cast<uint8_t>(side), 3, 5);
        config.identity.build.visual_pack_version = 2;
        config.identity.build.visual_pack_id[0] = 'p';
        config.identity.build.visual_pack_hash[0] = 9;
        config.identity.build.map_hash[10] = 4;
        config.identity.content_hash[3] = 8;
        config.identity.build.protocol_version = static_cast<uint32_t>(side + 90);  // the session sets this itself
        session[side] = std::make_unique<LockstepSession>(*sim[side], config);
        check(session[side]->add_peer(static_cast<uint8_t>(1 - side), link.end(side)) && session[side]->start(), "starts");
    }
    for (int i = 0; i < 20; ++i) {
        session[0]->advance();
        session[1]->advance();
    }
    check(session[0]->state() == SessionState::Running && sim[0]->simulation_tick() > 10, session[0]->failure_reason());
}

TEST(lockstep_refuses_a_wrong_player_slot_and_other_protocol_versions) {
    {  // Both believe they are player 0.
        LoopbackLink link;
        Simulation a, b;
        build_world(a);
        build_world(b);
        LockstepSession first(a, config_for(0, 3, 5)), second(b, config_for(0, 3, 5));
        check(first.add_peer(1, link.end(0)) && second.add_peer(1, link.end(1)) && first.start() && second.start(), "starts");
        first.poll();
        second.poll();
        check(first.state() == SessionState::Refused && second.state() == SessionState::Refused, "refused");
        check(first.failure_reason().find("leads to player 0") != std::string::npos, first.failure_reason());
    }
    // A peer built by hand: take our own hello off the wire and answer with an altered copy.
    const auto answer = [](const std::function<void(std::vector<uint8_t>&, Hello)>& reply, const char* expected) {
        LoopbackLink link;
        Simulation simulation;
        build_world(simulation);
        LockstepSession session(simulation, config_for(0, 3, 5));
        check(session.add_peer(1, link.end(0)) && session.start(), "starts");
        std::vector<uint8_t> bytes;
        check(link.end(1).receive(bytes), "our hello");
        Message message;
        check(decode(bytes, message) == DecodeError::None && std::holds_alternative<Hello>(message), "decodes");
        Hello theirs = std::get<Hello>(message);
        theirs.player = 1;
        reply(bytes, theirs);
        check(link.end(1).send(bytes), "sent");
        check(session.advance() == AdvanceResult::Stopped, "stops");
        check(session.state() == SessionState::Refused && session.failure_reason().find(expected) != std::string::npos,
              session.failure_reason());
        check(simulation.simulation_tick() == 0, "ran nothing");
    };
    answer([](std::vector<uint8_t>& bytes, Hello theirs) {
        theirs.build.protocol_version += 1;
        bytes = encode(theirs);
    }, "command protocol version differs");
    answer([](std::vector<uint8_t>& bytes, Hello theirs) {
        bytes = encode(theirs);
        bytes[4] = static_cast<uint8_t>(kLockstepProtocolVersion + 1);
    }, "lockstep protocol version differs: ours 1, theirs 2");
}

TEST(lockstep_hostile_messages_end_the_session_without_running_a_tick) {
    struct Case {
        const char* name;
        std::function<std::vector<std::vector<uint8_t>>(Pair&)> messages;  // sent as player 1, to player 0
        const char* expected;
    };
    const auto batch = [](uint32_t tick, uint8_t player) {
        CommandBatch b;
        b.tick = tick;
        b.player = player;
        return encode(b);
    };
    const std::vector<Case> cases = {
        {"empty", [](Pair&) { return std::vector<std::vector<uint8_t>>{{}}; }, "shorter than its header"},
        {"three bytes", [](Pair&) { return std::vector<std::vector<uint8_t>>{{1, 2, 3}}; }, "shorter than its header"},
        {"noise", [](Pair&) {
             mow::sim::Pcg32 random(7, 7);
             std::vector<uint8_t> noise(300);
             for (uint8_t& byte : noise) byte = static_cast<uint8_t>(random.next());
             return std::vector<std::vector<uint8_t>>{noise};
         }, "not a lockstep message"},
        {"truncated batch", [&](Pair&) { auto b = batch(25, 1); b.pop_back(); return std::vector<std::vector<uint8_t>>{b}; }, "wrong length"},
        {"a megabyte", [&](Pair&) { auto b = batch(25, 1); b.resize(1u << 20); return std::vector<std::vector<uint8_t>>{b}; }, "longer than any"},
        {"batch from the far future", [&](Pair&) { return std::vector<std::vector<uint8_t>>{batch(100000, 1)}; }, "outside the ticks"},
        {"batch just past the window", [&](Pair&) { return std::vector<std::vector<uint8_t>>{batch(26, 1)}; }, "outside the ticks"},
        {"batch for a tick already run", [&](Pair&) { return std::vector<std::vector<uint8_t>>{batch(20, 1)}; }, "outside the ticks"},
        {"two batches for one tick", [&](Pair&) { return std::vector<std::vector<uint8_t>>{batch(25, 1), batch(25, 1)}; }, "second batch"},
        {"batch in our name", [&](Pair&) { return std::vector<std::vector<uint8_t>>{batch(25, 0)}; }, "sent a batch as player 0"},
        {"an order for our unit in our name", [&](Pair& pair) {
             CommandBatch forged;
             forged.tick = 25;
             forged.player = 1;
             InputCommand stop = order(CommandType::STOP, pair.engineer(0), 1);
             stop.tick_id = 25;
             forged.commands = {stop};
             auto bytes = encode(forged);
             bytes[kBatchPrefixBytes + 8] = 0;  // the command's player byte
             return std::vector<std::vector<uint8_t>>{bytes};
         }, "field out of range"},
        {"hash off the checkpoints", [](Pair&) { return std::vector<std::vector<uint8_t>>{encode(StateHash{21, 1, 1})}; }, "not a checkpoint"},
        {"hash from the future", [](Pair&) { return std::vector<std::vector<uint8_t>>{encode(StateHash{1000, 1, 1})}; }, "not a checkpoint"},
        {"hash again", [](Pair&) { return std::vector<std::vector<uint8_t>>{encode(StateHash{5, 1, 1})}; }, "second hash"},
        {"hash in our name", [](Pair&) { return std::vector<std::vector<uint8_t>>{encode(StateHash{25, 0, 1})}; }, "sent a hash as player 0"},
        {"a second hello", [](Pair&) {
             Hello hello;
             hello.player = 1;
             return std::vector<std::vector<uint8_t>>{encode(hello)};
         }, "second hello"},
        {"another version mid-match", [&](Pair&) { auto b = batch(25, 1); b[4] = 9; return std::vector<std::vector<uint8_t>>{b}; }, "version differs"},
    };
    for (const Case& test : cases) {
        Pair pair(3, 5);
        pair.start();
        pair.run_to(20);
        pair.settle();
        check(pair.session[0]->confirmed_tick() == 20, "healthy at tick 20");
        for (const auto& message : test.messages(pair)) check(pair.link.end(1).send(message), "sent");
        pair.session[0]->poll();
        check(pair.session[0]->state() == SessionState::Failed, std::string(test.name) + " fails: " + pair.session[0]->failure_reason());
        check(pair.session[0]->failure_reason().find(test.expected) != std::string::npos,
              std::string(test.name) + " says why: " + pair.session[0]->failure_reason());
        check(pair.advance(0) == AdvanceResult::Stopped && pair.tick(0) == 20, std::string(test.name) + " runs nothing");
        check(!pair.session[0]->take_desync_report(), std::string(test.name) + " is not a desync");
    }
}

TEST(lockstep_a_closed_link_or_an_outside_change_stops_the_session) {
    {
        Pair pair;
        pair.start();
        pair.run_to(10);
        pair.link.close();
        for (int side = 0; side < 2; ++side) {
            check(pair.advance(side) == AdvanceResult::Stopped && pair.session[side]->state() == SessionState::Disconnected,
                  pair.session[side]->failure_reason());
            check(pair.tick(side) == 10, "ran nothing more");
        }
    }
    {
        Pair pair;
        pair.start();
        pair.run_to(10);
        pair.sim[0]->step();  // someone else drove the simulation
        check(pair.advance(0) == AdvanceResult::Stopped && pair.session[0]->state() == SessionState::Failed,
              pair.session[0]->failure_reason());
        check(pair.session[0]->failure_reason().find("outside the lockstep session") != std::string::npos, "says so");
    }
}

TEST(lockstep_setup_and_orders_are_checked) {
    LoopbackLink link, other;
    Simulation idle, simulation;
    build_world(simulation);
    {
        LockstepSession session(idle, config_for(0, 3, 5));
        check(!session.add_peer(0, link.end(0)), "not ourselves");
        check(!session.add_peer(2, link.end(0)), "not a player outside the match");
        check(!session.start() && session.failure_reason().find("exactly one link") != std::string::npos, "no peers");
        check(session.add_peer(1, link.end(0)) && !session.add_peer(1, other.end(0)), "one link each");
        check(!session.start() && session.failure_reason().find("not running") != std::string::npos, session.failure_reason());
        check(session.state() == SessionState::Idle && session.advance() == AdvanceResult::Stopped, "still idle");
    }
    for (const auto& [delay, interval] : std::vector<std::pair<uint32_t, uint32_t>>{
             {0, 5}, {kMaxInputDelayTicks + 1, 5}, {3, 0}, {3, kMaxHashIntervalTicks + 1}}) {
        LockstepSession session(simulation, config_for(0, delay, interval));
        check(session.add_peer(1, link.end(0)) && !session.start(), "out of range settings");
    }

    Pair pair(3, 5);
    const InputCommand mine = order(CommandType::STOP, pair.engineer(0), 0);
    check(pair.session[0]->submit({&mine, 1}) == 0, "no orders before the start");
    pair.start();
    check(pair.session[0]->submit({&mine, 1}) == 0, "nor during the handshake");
    pair.run_to(5);
    LockstepSession& session = *pair.session[0];
    const InputCommand theirs = order(CommandType::STOP, pair.engineer(1), 1);
    check(session.submit({&theirs, 1}) == 0, "only our own player's orders");
    check(session.submit({}) == 0, "not an empty order");
    check(session.submit(std::vector<InputCommand>(kMaxCommandsPerBatch + 1, mine)) == 0, "not more than a batch");
    // An order stays in one batch, so a second one that does not fit goes one tick later.
    const std::size_t most = kMaxCommandsPerBatch * 3 / 4;
    check(session.submit(std::vector<InputCommand>(most, mine)) == 8, "first");
    check(session.submit(std::vector<InputCommand>(most, mine)) == 9, "second");
    check(session.submit(std::vector<InputCommand>(kMaxCommandsPerBatch - most, mine)) == 9, "what fits joins it");
    for (size_t i = 2; i < kMaxPendingBatches; ++i) {
        check(session.submit(std::vector<InputCommand>(most, mine)) == 8 + static_cast<uint32_t>(i), "queued");
    }
    check(session.submit(std::vector<InputCommand>(most, mine)) == 0, "the backlog is bounded");
    pair.run_to(40);
    pair.settle();
    pair.check_identical_every_tick(40);
    check(pair.session[0]->state() == SessionState::Running, "still running");
}

TEST(lockstep_two_full_batches_in_one_tick_fit_the_simulation_queue) {
    Pair pair(3, 5);
    pair.start();
    pair.run_to(5);
    for (int side = 0; side < 2; ++side) {
        const std::vector<InputCommand> full(kMaxCommandsPerBatch, order(CommandType::STOP, pair.engineer(side), static_cast<uint8_t>(side)));
        check(pair.session[side]->submit(full) == 8, "both for tick 8");
    }
    pair.run_to(12);
    check(pair.sim[0]->command_log().size() == 2 * kMaxCommandsPerBatch, "all ran");
    check(pair.session[0]->state() == SessionState::Running && pair.session[1]->state() == SessionState::Running,
          "and nothing stopped the match");
    pair.check_identical_every_tick(12);
}

// The queue holds two ticks' worth: two players' batches and whatever orders the tick gave itself (the AI's).
// When they do not all fit, no peer drops any of them: the match stops, saying at which tick.
TEST(lockstep_a_command_queue_with_no_room_stops_every_peer_at_that_tick_and_drops_nothing) {
    Pair pair(3, 5);
    pair.start();
    pair.run_to(5);
    for (int side = 0; side < 2; ++side) {
        const std::vector<InputCommand> full(kMaxCommandsPerBatch, order(CommandType::STOP, pair.engineer(side), static_cast<uint8_t>(side)));
        check(pair.session[side]->submit(full) == 8, "both for tick 8");
    }
    pair.run_to(7);
    // One order the simulation queued for itself, the same on both peers, as the AI's would be.
    for (int side = 0; side < 2; ++side) {
        InputCommand own = order(CommandType::STOP, pair.engineer(1), 1);
        own.tick_id = 8;
        check(test_access(*pair.sim[side]).command_manager().inject_local_command(own), "queued");
    }
    pair.rounds(20);
    for (int side = 0; side < 2; ++side) {
        check(pair.session[side]->state() == SessionState::Failed, "stopped: " + pair.session[side]->failure_reason());
        check(pair.session[side]->failure_reason().find("overflowed at tick 8") != std::string::npos,
              "and says where: " + pair.session[side]->failure_reason());
        check(pair.tick(side) == 7, "tick 8 never ran");
        check(pair.sim[side]->command_log().empty(), "and none of its orders ran either");
    }
}

// A queue that differs on one peer alone cannot make the two drop different orders.
TEST(lockstep_a_queue_overflow_on_one_peer_alone_never_lets_it_go_on) {
    Pair pair(3, 5);
    pair.start();
    pair.run_to(5);
    for (int side = 0; side < 2; ++side) {
        const std::vector<InputCommand> full(kMaxCommandsPerBatch, order(CommandType::STOP, pair.engineer(side), static_cast<uint8_t>(side)));
        check(pair.session[side]->submit(full) == 8, "both for tick 8");
    }
    pair.run_to(7);
    InputCommand stray = order(CommandType::STOP, pair.engineer(1), 1);
    stray.tick_id = 8;
    check(test_access(*pair.sim[1]).command_manager().inject_local_command(stray), "queued on one peer alone");
    pair.rounds(400);
    check(pair.session[1]->state() == SessionState::Failed && pair.tick(1) == 7, "the peer with no room stopped: " +
          pair.session[1]->failure_reason());
    // The other runs what it was sent and then waits for a peer that will send no more.
    check(pair.session[0]->state() == SessionState::Running && pair.tick(0) < 20, "the other stalls within the delay");
    check(pair.session[0]->waiting_for() == 0b010, "waiting for that peer");
}

// --- The TCP adapter (src/network/tcp_link.hpp), on this machine's loopback interface. ---

namespace {

void connect_pair(rts::TcpLink& server, rts::TcpLink& client, uint16_t port) {
    check(server.state() == LinkState::Connecting, "not connected yet");
    check(server.socket().listen(port), "loopback TCP unavailable: the transport proof was not executed");
    bool connected = false;
    std::thread connector([&] { connected = client.socket().connect("127.0.0.1", port); });
    const bool accepted = server.socket().accept();
    connector.join();
    check(accepted && connected, "connected");
}

template <typename Done>
bool wait_for(Done&& done) {
    for (int i = 0; i < 5000; ++i) {
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

}  // namespace

TEST(lockstep_over_the_existing_tcp_stack_keeps_two_matches_identical) {
    rts::TcpLink server, client;
    connect_pair(server, client, 51236);
    Transport* transport[2] = {&server, &client};
    std::unique_ptr<Simulation> sim[2];
    std::unique_ptr<LockstepSession> session[2];
    for (int side = 0; side < 2; ++side) {
        sim[side] = std::make_unique<Simulation>();
        build_world(*sim[side]);
        session[side] = std::make_unique<LockstepSession>(*sim[side], config_for(static_cast<uint8_t>(side), 3, 5));
        check(session[side]->add_peer(static_cast<uint8_t>(1 - side), *transport[side]) && session[side]->start(), "starts");
    }
    std::map<uint32_t, uint64_t> hashes[2];
    bool ordered[2] = {false, false};
    const bool finished = wait_for([&] {
        bool progressed = true;
        while (progressed) {
            progressed = false;
            for (int side = 0; side < 2; ++side) {
                if (sim[side]->simulation_tick() >= 100) {
                    session[side]->poll();
                    continue;
                }
                if (!ordered[side] && session[side]->state() == SessionState::Running) {
                    // A full batch: a message longer than one read from the socket.
                    const std::vector<InputCommand> full(kMaxCommandsPerBatch,
                        order(CommandType::STOP, sim[0]->world_summary().engineer[side], static_cast<uint8_t>(side)));
                    ordered[side] = session[side]->submit(full) != 0;
                }
                if (session[side]->advance() == AdvanceResult::Advanced) {
                    hashes[side][sim[side]->simulation_tick()] = sim[side]->full_state_hash();
                    progressed = true;
                }
            }
        }
        return session[0]->confirmed_tick() == 100 && session[1]->confirmed_tick() == 100;
    });
    check(finished, "both reach tick 100 and agree: " + session[0]->failure_reason() + " / " + session[1]->failure_reason());
    check(hashes[0].size() == 100 && hashes[0] == hashes[1], "identical at every tick");
    check(sim[0]->command_log().size() == 2 * kMaxCommandsPerBatch && sim[1]->command_log().size() == 2 * kMaxCommandsPerBatch, "orders crossed");

    client.close();
    check(wait_for([&] {
              session[0]->poll();
              return session[0]->state() == SessionState::Disconnected;
          }),
          "the other side notices the link closing: " + session[0]->failure_reason());
}

TEST(lockstep_tcp_framing_reassembles_split_frames_and_drops_a_bad_stream) {
    const std::vector<uint8_t> frame = {3, 0, 0, 0, 'a', 'b', 'c'};
    std::vector<uint8_t> message;
    {
        rts::TcpLink server, client;
        connect_pair(server, client, 51237);
        check(!server.send(std::vector<uint8_t>{}) && !server.send(std::vector<uint8_t>(kMaxMessageBytes + 1, 1)),
              "refuses to send what the other end would refuse");
        // Half a frame is not a message; the rest completes it. Two frames in one write come out one by one.
        check(client.socket().write(frame.data(), 5) == 5, "first part");
        check(!wait_for([&] { return server.receive(message) ? true : false; }) , "nothing yet");
        std::vector<uint8_t> rest(frame.begin() + 5, frame.end());
        rest.insert(rest.end(), frame.begin(), frame.end());
        check(client.socket().write(rest.data(), rest.size()) == rest.size(), "the rest");
        for (int i = 0; i < 2; ++i) {
            check(wait_for([&] { return server.receive(message); }) && message == std::vector<uint8_t>({'a', 'b', 'c'}), "a frame");
        }
        // A whole frame sent just before closing still arrives; the half frame after it does not.
        check(client.socket().write(frame.data(), frame.size()) == frame.size() && client.socket().write(frame.data(), 5) == 5, "sent");
        client.close();
        check(wait_for([&] { return server.receive(message); }), "the last whole frame");
        check(wait_for([&] { return !server.receive(message) && server.state() == LinkState::Closed; }), "then closed");
        check(!server.send(frame), "nothing more goes out");
    }
    for (const std::vector<uint8_t>& bad : {std::vector<uint8_t>{0xFF, 0xFF, 0xFF, 0xFF, 1}, std::vector<uint8_t>{0, 0, 0, 0}}) {
        rts::TcpLink server, client;
        connect_pair(server, client, 51238);
        check(client.socket().write(bad.data(), bad.size()) == bad.size(), "sent");
        check(wait_for([&] { return !server.receive(message) && server.state() == LinkState::Closed; }),
              "an impossible length closes the link");
    }
}
