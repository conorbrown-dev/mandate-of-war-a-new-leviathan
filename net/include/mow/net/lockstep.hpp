#pragma once
// Lockstep: every peer runs the same simulation and sends only its own orders
// and, now and then, a hash of its whole state. Nothing else about the game
// crosses the network.
//
// Ticks and the input delay. An order handed to submit() while the simulation is
// at tick T, before advance() is next called, runs at tick T + input_delay on
// every peer (a delay of 1 is "the next tick", as offline). For every tick each
// peer sends one batch of its own orders, empty or not, and a peer runs a tick
// only when it holds every player's batch for it. A slow or silent peer
// therefore stalls the others; it can never make them diverge. The batch for
// tick T + input_delay is closed by the first advance() at tick T, so orders
// submitted while stalled go one tick later. submit() returns the tick an order
// will run on.
//
// Running a tick. The batches are put in the simulation's local command queue in
// player id order and Simulation::step() runs once, so an order goes through the
// same rules as an offline one (validation one command at a time, formation
// grouping). A command that has become invalid is refused by the simulation the
// same way everywhere.
//
// Desyncs. Every hash_interval ticks the peers exchange
// Simulation::full_state_hash(). Checkpoints are compared oldest first, so the
// report names the first one that differs. The session then stops for good.
//
// What the caller must do:
//   - build the same world on every peer, including the settings that are part of
//     the state (AI on or off, intelligence tracking), then start();
//   - give orders only through submit(). Anything else that changes the
//     simulation on one peer alone (an issue_*_command call, a direct setter)
//     shows up as a desync;
//   - call advance() when its frame clock says a tick is due, and poll() while
//     idle. There is no clock in here, so timing a silent peer out is the
//     caller's decision (waiting_for() says who);
//   - keep the simulation and the transports alive while the session is.
//
// Not thread safe: use from the thread that owns the simulation.

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "mow/net/transport.hpp"
#include "mow/net/wire.hpp"
#include "network/types.hpp"

namespace rts {
class Simulation;
}

namespace mow::net {

inline constexpr std::uint32_t kMaxInputDelayTicks = 100;   // 5 seconds
inline constexpr std::uint32_t kMaxHashIntervalTicks = 1200;  // one minute
// A peer stops (as for a missing batch) while this many checkpoints await a peer's
// hash, so a divergence cannot go unnoticed for longer than that.
inline constexpr std::size_t kMaxUnconfirmedCheckpoints = 8;
// Batches of local orders that may be waiting to be sent before submit() refuses.
inline constexpr std::size_t kMaxPendingBatches = 16;
// Messages read from one peer in one poll, so a flood cannot hold the frame.
inline constexpr std::size_t kMaxMessagesPerPoll = 1024;

// What must be the same in two builds for them to play together, beyond the world
// itself (which the starting state hash covers).
struct MatchIdentity {
    // client_version, map_hash, content_version_* and the visual pack fields, as in the
    // old handshake. The session sets protocol_version and zeroes the padding. A visual
    // pack is checked only if either peer declares one.
    rts::ConnectionHandshake build{};
    // The hash of the content the match is played from: rts::content::match_content_hash
    // (src/content/content_hash.hpp). mow_net only compares it. It covers the map, so a host
    // that sets it may leave build.map_hash zero. All zero only in a host with no content.
    std::array<std::uint8_t, kContentHashBytes> content_hash{};
};

struct LockstepConfig {
    std::uint8_t local_player = 0;
    std::uint8_t player_mask = 0b011;  // bit n set: player n plays and sends orders
    std::uint32_t input_delay_ticks = 3;
    std::uint32_t hash_interval_ticks = 20;
    MatchIdentity identity;
};

struct DesyncReport {
    std::uint32_t tick = 0;  // the first compared checkpoint that differs
    std::uint8_t local_player = 0;
    std::uint8_t remote_player = 0;
    std::uint64_t local_hash = 0;
    std::uint64_t remote_hash = 0;

    std::string describe() const;
};

enum class SessionState : std::uint8_t {
    Idle,          // not started
    Handshaking,   // waiting for every peer's Hello
    Running,
    // The rest are final.
    Refused,       // a peer's Hello does not match ours
    Desynced,      // the states differ
    Failed,        // a peer broke the protocol, or the simulation was changed under us
    Disconnected   // a link closed
};

enum class AdvanceResult : std::uint8_t {
    Advanced,  // exactly one tick ran
    Waiting,   // no tick ran: waiting_for() says whose data is missing
    Stopped    // no tick ran and none will: see state() and failure_reason()
};

class LockstepSession {
public:
    LockstepSession(rts::Simulation& simulation, const LockstepConfig& config);
    LockstepSession(const LockstepSession&) = delete;
    LockstepSession& operator=(const LockstepSession&) = delete;

    // One link to each other player, before start(). The link must lead to that player.
    bool add_peer(std::uint8_t player, Transport& link);
    // Checks the setup, notes the starting tick and state hash and sends our Hello.
    // False leaves the session Idle, with failure_reason() saying what is wrong.
    bool start();

    // Reads and handles what has arrived. Runs no tick.
    void poll();
    // Polls, sends any batch that is due, and runs one tick if every batch for it is here.
    AdvanceResult advance();

    // Schedules orders from the local player. They stay together in one batch (so a
    // formation stays one). The tick_id field is overwritten with the tick they run on,
    // which is returned. 0 means refused: not Running, none or too many commands, a
    // command for another player, or too many orders already waiting.
    std::uint32_t submit(std::span<const rts::InputCommand> commands);

    SessionState state() const { return state_; }
    // Why the session is in a final state (or why start() said no). Empty otherwise.
    const std::string& failure_reason() const { return failure_reason_; }
    // The desync, the first time this is called after it was found; empty ever after.
    std::optional<DesyncReport> take_desync_report();

    // The tick advance() would run next.
    std::uint32_t next_tick() const { return tick_ + 1; }
    // After advance() returned Waiting: bit n set means player n is being waited for.
    std::uint8_t waiting_for() const { return waiting_for_; }
    // The newest checkpoint every peer has agreed on; the starting tick before the first.
    std::uint32_t confirmed_tick() const { return confirmed_tick_; }
    // The newest tick our orders have been sent for.
    std::uint32_t sealed_through() const { return sealed_through_; }
    // The newest tick this player's orders have arrived for; 0 if none has. When two machines
    // wait on each other, these two numbers say in which direction the messages stopped.
    std::uint32_t heard_through(std::uint8_t player) const;
    // The most commands one player's batch for one tick may hold: an equal share of the
    // simulation's command queue, and never more than a batch on the wire. With every player
    // sending a full batch they all fit, so a tick's orders are never dropped. The queue also
    // takes the orders the tick gives itself (the AI's); if those and the batches do not fit,
    // the session ends (Failed) before the tick runs, saying at which tick: dropping orders
    // would be silent, and peers whose queues differed would drop different ones.
    std::size_t max_commands_per_batch() const;

private:
    struct Peer {
        std::uint8_t player = 0;
        Transport* link = nullptr;
        bool hello_received = false;
        std::uint32_t heard_through = 0;  // the newest tick a batch has arrived for
        std::map<std::uint32_t, std::vector<rts::InputCommand>> batches;  // by tick, not yet run
        std::map<std::uint32_t, std::uint64_t> hashes;                    // by tick, not yet confirmed
    };
    struct Checkpoint {
        std::uint32_t tick = 0;
        std::uint64_t hash = 0;
    };

    bool live() const { return state_ == SessionState::Handshaking || state_ == SessionState::Running; }
    // Moves to a final state. The first one wins.
    void end(SessionState state, std::string reason);
    void drain(Peer& peer);
    void handle(Peer& peer, std::span<const std::uint8_t> bytes);
    void on_hello(Peer& peer, const Hello& hello);
    void on_batch(Peer& peer, CommandBatch&& batch);
    void on_state_hash(Peer& peer, const StateHash& state_hash);
    std::string hello_mismatch(const Peer& peer, const Hello& theirs) const;
    Hello local_hello() const;
    void begin_running();
    void seal_next_batch();
    void broadcast(const std::vector<std::uint8_t>& message);
    // False when the tick's orders do not fit the queue: the session has ended and no tick ran.
    bool run_tick(std::uint32_t tick);
    void compare_checkpoints();
    bool simulation_is_ours();

    rts::Simulation& simulation_;
    LockstepConfig config_;
    std::vector<Peer> peers_;  // in player id order
    SessionState state_ = SessionState::Idle;
    std::string failure_reason_;
    std::optional<DesyncReport> desync_;

    std::uint32_t start_tick_ = 0;
    std::uint64_t start_state_hash_ = 0;
    std::uint32_t tick_ = 0;            // the last tick run
    std::uint32_t sealed_through_ = 0;  // the newest tick our batch has been sent for
    std::uint32_t confirmed_tick_ = 0;
    std::uint8_t waiting_for_ = 0;

    std::deque<std::vector<rts::InputCommand>> open_batches_;  // local orders not yet sent
    std::map<std::uint32_t, std::vector<rts::InputCommand>> local_batches_;  // sent, not yet run
    std::deque<Checkpoint> unconfirmed_;  // our hashes, oldest first
};

}  // namespace mow::net
