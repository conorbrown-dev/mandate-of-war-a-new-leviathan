#include "mow/net/lockstep.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <utility>
#include <variant>

// The simulation's headers are legacy code that is not built with this library's warnings.
#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include "simulation/command_manager.hpp"
#include "simulation/simulation.hpp"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace mow::net {

namespace {

constexpr std::uint8_t bit(std::uint8_t player) { return static_cast<std::uint8_t>(1u << player); }

std::string player_name(std::uint8_t player) { return "player " + std::to_string(player); }

std::string hex(std::uint64_t value) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string text(16, '0');
    for (std::size_t index = 0; index < text.size(); ++index) {
        text[text.size() - 1 - index] = kDigits[(value >> (4 * index)) & 0xFu];
    }
    return text;
}

std::string differ(const char* what, std::uint64_t ours, std::uint64_t theirs) {
    return std::string(what) + " differs: ours " + std::to_string(ours) + ", theirs " + std::to_string(theirs);
}

bool declares_visual_pack(const rts::ConnectionHandshake& build) {
    const auto set = [](std::uint8_t byte) { return byte != 0; };
    return build.visual_pack_version != 0 ||
           std::any_of(std::begin(build.visual_pack_id), std::end(build.visual_pack_id), set) ||
           std::any_of(std::begin(build.visual_pack_hash), std::end(build.visual_pack_hash), set);
}

}  // namespace

std::string DesyncReport::describe() const {
    return "desync at tick " + std::to_string(tick) + ": " + player_name(local_player) + " has state " +
           hex(local_hash) + ", " + player_name(remote_player) + " has " + hex(remote_hash);
}

LockstepSession::LockstepSession(rts::Simulation& simulation, const LockstepConfig& config)
    : simulation_(simulation), config_(config) {
    config_.identity.build.protocol_version = rts::NETWORK_PROTOCOL_VERSION;
    std::memset(config_.identity.build.padding, 0, sizeof(config_.identity.build.padding));
}

bool LockstepSession::add_peer(std::uint8_t player, Transport& link) {
    if (state_ != SessionState::Idle) return false;
    if (player >= kMaxPlayers || player == config_.local_player || (config_.player_mask & bit(player)) == 0) return false;
    for (const Peer& peer : peers_) {
        if (peer.player == player || peer.link == &link) return false;
    }
    Peer peer;
    peer.player = player;
    peer.link = &link;
    const auto after = std::find_if(peers_.begin(), peers_.end(),
                                    [player](const Peer& other) { return other.player > player; });
    peers_.insert(after, std::move(peer));
    return true;
}

bool LockstepSession::start() {
    if (state_ != SessionState::Idle) return false;
    const auto refuse = [this](const char* reason) {
        failure_reason_ = reason;
        return false;
    };
    const std::uint8_t local = config_.local_player;
    if (local >= kMaxPlayers || config_.player_mask >= (1u << kMaxPlayers) || (config_.player_mask & bit(local)) == 0) {
        return refuse("the player ids are not valid");
    }
    std::uint8_t linked = bit(local);
    for (const Peer& peer : peers_) linked = static_cast<std::uint8_t>(linked | bit(peer.player));
    if (peers_.empty() || linked != config_.player_mask) return refuse("every other player needs exactly one link");
    if (config_.input_delay_ticks < 1 || config_.input_delay_ticks > kMaxInputDelayTicks) {
        return refuse("the input delay is out of range");
    }
    if (config_.hash_interval_ticks < 1 || config_.hash_interval_ticks > kMaxHashIntervalTicks) {
        return refuse("the hash interval is out of range");
    }
    if (!simulation_.is_running()) return refuse("the simulation is not running");
    if (simulation_.playing_back()) return refuse("the simulation is playing back a recording");
    for (const Peer& peer : peers_) {
        if (peer.link->state() != LinkState::Connected) return refuse("a link is not connected");
    }

    failure_reason_.clear();
    start_tick_ = tick_ = sealed_through_ = confirmed_tick_ = simulation_.simulation_tick();
    start_state_hash_ = simulation_.full_state_hash();
    state_ = SessionState::Handshaking;
    broadcast(encode(local_hello()));
    return true;
}

Hello LockstepSession::local_hello() const {
    Hello hello;
    hello.build = config_.identity.build;
    hello.content_hash = config_.identity.content_hash;
    hello.player = config_.local_player;
    hello.player_mask = config_.player_mask;
    hello.input_delay_ticks = config_.input_delay_ticks;
    hello.hash_interval_ticks = config_.hash_interval_ticks;
    hello.start_tick = start_tick_;
    hello.start_state_hash = start_state_hash_;
    return hello;
}

std::string LockstepSession::hello_mismatch(const Peer& peer, const Hello& theirs) const {
    const Hello ours = local_hello();
    const rts::ConnectionHandshake& a = ours.build;
    const rts::ConnectionHandshake& b = theirs.build;
    if (a.protocol_version != b.protocol_version) {
        return differ("command protocol version", a.protocol_version, b.protocol_version);
    }
    if (a.client_version != b.client_version) return differ("game version", a.client_version, b.client_version);
    if (a.content_version_major != b.content_version_major || a.content_version_minor != b.content_version_minor ||
        a.content_version_patch != b.content_version_patch) {
        return "content version differs";
    }
    if (std::memcmp(a.map_hash, b.map_hash, sizeof(a.map_hash)) != 0) return "map hash differs";
    if (ours.content_hash != theirs.content_hash) return "content hash differs";
    if ((declares_visual_pack(a) || declares_visual_pack(b)) && !rts::connection_handshake_visual_pack_compatible(a, b)) {
        return "visual pack differs";
    }
    if (ours.player_mask != theirs.player_mask) return differ("set of players", ours.player_mask, theirs.player_mask);
    if (theirs.player != peer.player) {
        return "the link for " + player_name(peer.player) + " leads to " + player_name(theirs.player);
    }
    if (ours.input_delay_ticks != theirs.input_delay_ticks) {
        return differ("input delay", ours.input_delay_ticks, theirs.input_delay_ticks);
    }
    if (ours.hash_interval_ticks != theirs.hash_interval_ticks) {
        return differ("hash interval", ours.hash_interval_ticks, theirs.hash_interval_ticks);
    }
    if (ours.start_tick != theirs.start_tick) return differ("starting tick", ours.start_tick, theirs.start_tick);
    if (ours.start_state_hash != theirs.start_state_hash) {
        return "starting world differs: ours " + hex(ours.start_state_hash) + ", theirs " + hex(theirs.start_state_hash);
    }
    return {};
}

void LockstepSession::end(SessionState state, std::string reason) {
    if (!live()) return;
    state_ = state;
    failure_reason_ = std::move(reason);
    waiting_for_ = 0;
}

void LockstepSession::poll() {
    if (!live()) return;
    for (Peer& peer : peers_) drain(peer);
    // Closed links are looked at only after everything has been read, so that what a peer
    // sent before it went (a hash that proves a desync, say) is still acted on.
    for (Peer& peer : peers_) {
        if (!live()) return;
        if (peer.link->state() != LinkState::Closed) continue;
        drain(peer);
        end(SessionState::Disconnected, "the link to " + player_name(peer.player) + " closed");
    }
}

void LockstepSession::drain(Peer& peer) {
    std::vector<std::uint8_t> message;
    for (std::size_t count = 0; count < kMaxMessagesPerPoll && live() && peer.link->receive(message); ++count) {
        handle(peer, message);
    }
}

void LockstepSession::handle(Peer& peer, std::span<const std::uint8_t> bytes) {
    Message message;
    std::uint16_t peer_version = 0;
    const DecodeError error = decode(bytes, message, &peer_version);
    if (error == DecodeError::VersionMismatch && !peer.hello_received) {
        end(SessionState::Refused, differ("lockstep protocol version", kLockstepProtocolVersion, peer_version));
        return;
    }
    if (error != DecodeError::None) {
        end(SessionState::Failed, player_name(peer.player) + " sent a bad message: " + net::describe(error));
        return;
    }
    if (const auto* hello = std::get_if<Hello>(&message)) {
        on_hello(peer, *hello);
    } else if (auto* batch = std::get_if<CommandBatch>(&message)) {
        on_batch(peer, std::move(*batch));
    } else if (const auto* state_hash = std::get_if<StateHash>(&message)) {
        on_state_hash(peer, *state_hash);
    }
}

void LockstepSession::on_hello(Peer& peer, const Hello& hello) {
    if (peer.hello_received) {
        end(SessionState::Failed, player_name(peer.player) + " sent a second hello");
        return;
    }
    std::string mismatch = hello_mismatch(peer, hello);
    if (!mismatch.empty()) {
        end(SessionState::Refused, player_name(peer.player) + " refused: " + mismatch);
        return;
    }
    peer.hello_received = true;
    if (std::all_of(peers_.begin(), peers_.end(), [](const Peer& other) { return other.hello_received; })) {
        begin_running();
    }
}

// A batch or hash is accepted only for a tick an honest peer could have reached. A peer
// runs tick t only with our batch for t, so it is never past sealed_through_, and it
// sends batches at most input_delay beyond where it is. That also bounds what is stored.
// (A batch may overtake its sender's Hello; it is kept, and nothing runs without both.)
void LockstepSession::on_batch(Peer& peer, CommandBatch&& batch) {
    if (batch.player != peer.player) {
        end(SessionState::Failed, player_name(peer.player) + " sent a batch as " + player_name(batch.player));
        return;
    }
    if (batch.commands.size() > max_commands_per_batch()) {
        end(SessionState::Failed, player_name(peer.player) + " sent " + std::to_string(batch.commands.size()) +
                                      " orders for one tick, more than a player's share");
        return;
    }
    const std::uint64_t newest = static_cast<std::uint64_t>(sealed_through_) + config_.input_delay_ticks;
    if (batch.tick <= tick_ || batch.tick > newest) {
        end(SessionState::Failed, player_name(peer.player) + " sent a batch for tick " + std::to_string(batch.tick) +
                                      ", outside the ticks that can be due");
        return;
    }
    const std::uint32_t tick = batch.tick;
    peer.heard_through = std::max(peer.heard_through, tick);
    if (!peer.batches.emplace(tick, std::move(batch.commands)).second) {
        end(SessionState::Failed, player_name(peer.player) + " sent a second batch for tick " + std::to_string(tick));
    }
}

void LockstepSession::on_state_hash(Peer& peer, const StateHash& state_hash) {
    if (state_hash.player != peer.player) {
        end(SessionState::Failed, player_name(peer.player) + " sent a hash as " + player_name(state_hash.player));
        return;
    }
    const std::uint32_t tick = state_hash.tick;
    if (tick <= start_tick_ || (tick - start_tick_) % config_.hash_interval_ticks != 0 || tick > sealed_through_) {
        end(SessionState::Failed, player_name(peer.player) + " sent a hash for tick " + std::to_string(tick) +
                                      ", which is not a checkpoint that can be due");
        return;
    }
    if (tick <= confirmed_tick_ || !peer.hashes.emplace(tick, state_hash.hash).second) {
        end(SessionState::Failed, player_name(peer.player) + " sent a second hash for tick " + std::to_string(tick));
        return;
    }
    compare_checkpoints();
}

void LockstepSession::compare_checkpoints() {
    while (state_ == SessionState::Running && !unconfirmed_.empty()) {
        const Checkpoint checkpoint = unconfirmed_.front();
        bool everyone = true;
        for (const Peer& peer : peers_) {
            const auto theirs = peer.hashes.find(checkpoint.tick);
            if (theirs == peer.hashes.end()) {
                everyone = false;
                continue;
            }
            if (theirs->second != checkpoint.hash) {
                const DesyncReport report{checkpoint.tick, config_.local_player, peer.player, checkpoint.hash,
                                          theirs->second};
                desync_ = report;
                end(SessionState::Desynced, report.describe());
                return;
            }
        }
        if (!everyone) return;
        for (Peer& peer : peers_) peer.hashes.erase(checkpoint.tick);
        confirmed_tick_ = checkpoint.tick;
        unconfirmed_.pop_front();
    }
}

std::uint32_t LockstepSession::heard_through(std::uint8_t player) const {
    for (const Peer& peer : peers_) {
        if (peer.player == player) return peer.heard_through;
    }
    return 0;
}

std::optional<DesyncReport> LockstepSession::take_desync_report() {
    return std::exchange(desync_, std::nullopt);
}

void LockstepSession::broadcast(const std::vector<std::uint8_t>& message) {
    for (Peer& peer : peers_) {
        if (!live()) return;
        if (peer.link->send(message)) continue;
        drain(peer);  // as in poll(): act on what arrived before giving the link up
        end(SessionState::Disconnected, "could not send to " + player_name(peer.player));
    }
}

void LockstepSession::begin_running() {
    state_ = SessionState::Running;
    // Nobody can have given an order for the ticks inside the first delay, but their
    // batches are sent like any other, so that "every batch, every tick" has no exceptions.
    while (state_ == SessionState::Running && sealed_through_ < start_tick_ + config_.input_delay_ticks - 1) {
        seal_next_batch();
    }
}

void LockstepSession::seal_next_batch() {
    CommandBatch batch;
    batch.tick = sealed_through_ + 1;
    batch.player = config_.local_player;
    if (!open_batches_.empty()) {
        batch.commands = std::move(open_batches_.front());
        open_batches_.pop_front();
    }
    for (rts::InputCommand& command : batch.commands) command.tick_id = batch.tick;
    const std::vector<std::uint8_t> message = encode(batch);
    // Recorded before it is sent: while sending, a peer's reply to it may already be read.
    sealed_through_ = batch.tick;
    local_batches_.emplace(batch.tick, std::move(batch.commands));
    broadcast(message);
}

std::size_t LockstepSession::max_commands_per_batch() const {
    const auto players = static_cast<std::size_t>(std::popcount(config_.player_mask));
    const std::size_t share = simulation_.command_manager().capacity() / std::max<std::size_t>(players, 1);
    return std::min(share, kMaxCommandsPerBatch);
}

std::uint32_t LockstepSession::submit(std::span<const rts::InputCommand> commands) {
    const std::size_t limit = max_commands_per_batch();
    if (state_ != SessionState::Running || commands.empty() || commands.size() > limit) return 0;
    for (const rts::InputCommand& command : commands) {
        if (command.player_id != config_.local_player) return 0;
    }
    if (open_batches_.empty() || open_batches_.back().size() + commands.size() > limit) {
        if (open_batches_.size() >= kMaxPendingBatches) return 0;
        open_batches_.emplace_back();
    }
    open_batches_.back().insert(open_batches_.back().end(), commands.begin(), commands.end());
    return sealed_through_ + static_cast<std::uint32_t>(open_batches_.size());
}

bool LockstepSession::simulation_is_ours() {
    if (simulation_.is_running() && simulation_.simulation_tick() == tick_) {
        return true;
    }
    end(SessionState::Failed, "the simulation was stopped or stepped outside the lockstep session");
    return false;
}

AdvanceResult LockstepSession::advance() {
    waiting_for_ = 0;
    poll();
    if (state_ == SessionState::Handshaking) {
        for (const Peer& peer : peers_) {
            if (!peer.hello_received) waiting_for_ = static_cast<std::uint8_t>(waiting_for_ | bit(peer.player));
        }
        return AdvanceResult::Waiting;
    }
    if (state_ != SessionState::Running || !simulation_is_ours()) return AdvanceResult::Stopped;

    while (state_ == SessionState::Running && sealed_through_ < tick_ + config_.input_delay_ticks) seal_next_batch();
    if (state_ != SessionState::Running) return AdvanceResult::Stopped;

    const std::uint32_t next = tick_ + 1;
    for (const Peer& peer : peers_) {
        if (!peer.batches.contains(next)) waiting_for_ = static_cast<std::uint8_t>(waiting_for_ | bit(peer.player));
    }
    if (waiting_for_ == 0 && unconfirmed_.size() >= kMaxUnconfirmedCheckpoints) {
        for (const Peer& peer : peers_) {
            if (!peer.hashes.contains(unconfirmed_.front().tick)) {
                waiting_for_ = static_cast<std::uint8_t>(waiting_for_ | bit(peer.player));
            }
        }
    }
    if (waiting_for_ != 0) return AdvanceResult::Waiting;

    if (!run_tick(next)) return AdvanceResult::Stopped;
    return simulation_.simulation_tick() == next ? AdvanceResult::Advanced : AdvanceResult::Stopped;
}

bool LockstepSession::run_tick(std::uint32_t tick) {
    // All of the tick's orders go in, or the tick is not run (max_commands_per_batch).
    std::size_t incoming = local_batches_.at(tick).size();
    for (const Peer& other : peers_) incoming += other.batches.at(tick).size();
    const std::size_t waiting = simulation_.command_manager().local_command_count();
    const std::size_t capacity = simulation_.command_manager().capacity();
    if (waiting + incoming > capacity) {
        end(SessionState::Failed, "the command queue overflowed at tick " + std::to_string(tick) + ": " +
                                      std::to_string(waiting) + " orders were waiting and " + std::to_string(incoming) +
                                      " more arrived, and it holds " + std::to_string(capacity) +
                                      "; the match stops rather than drop any");
        return false;
    }
    // Player id order, the same on every peer.
    const auto queue = [this](const std::vector<rts::InputCommand>& commands) {
        if (!commands.empty()) simulation_.queue_received_commands(commands);
    };
    auto peer = peers_.begin();
    for (std::uint8_t player = 0; player < kMaxPlayers; ++player) {
        if (player == config_.local_player) {
            queue(local_batches_.at(tick));
        } else if (peer != peers_.end() && peer->player == player) {
            queue(peer->batches.at(tick));
            ++peer;
        }
    }
    simulation_.step();
    tick_ = tick;
    local_batches_.erase(tick);
    for (Peer& other : peers_) other.batches.erase(tick);

    if ((tick - start_tick_) % config_.hash_interval_ticks != 0) return true;
    const std::uint64_t hash = simulation_.full_state_hash();
    unconfirmed_.push_back({tick, hash});
    broadcast(encode(StateHash{tick, config_.local_player, hash}));
    compare_checkpoints();
    return true;
}

}  // namespace mow::net
