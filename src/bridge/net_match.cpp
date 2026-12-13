#include "bridge/net_match.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

#include "ai/ai_manager.hpp"
#include "content/content_hash.hpp"
#include "simulation/save_game.hpp"
#include "simulation/world_setup.hpp"

namespace rts::bridge {

namespace {

// The most one frame adds to a waiting time: a machine that hitches for half a minute must not,
// on that account alone, give up its peer on the next frame.
constexpr double kMaxCountedSeconds = 1.0;

std::string players_in(std::uint8_t mask) {
    std::string text;
    for (unsigned player = 0; player < 8; ++player) {
        if ((mask & (1u << player)) == 0) continue;
        if (!text.empty()) text += " and ";
        text += "player " + std::to_string(player);
    }
    return text.empty() ? std::string("the other player") : text;
}

std::string whole_seconds(double seconds) { return std::to_string(static_cast<long long>(std::ceil(seconds))) + " seconds"; }

// Text into a fixed field of the handshake, zero filled, cut off if it is longer.
template <std::size_t N>
void put_text(std::uint8_t (&field)[N], const std::string& text) {
    std::memset(field, 0, N);
    std::memcpy(field, text.data(), std::min(text.size(), N));
}

}  // namespace

mow::net::MatchIdentity make_match_identity(const ScenarioDefinition& scenario, const VisualPack& pack) {
    mow::net::MatchIdentity identity;
    identity.build.client_version = kNetworkBuildVersion;
    identity.build.content_version_major = kSaveFormatVersion;
    put_text(identity.build.map_hash, scenario.id);
    identity.content_hash = content::match_content_hash(scenario);
    if (!pack.id.empty()) {
        put_text(identity.build.visual_pack_id, pack.id);
        identity.build.visual_pack_version = pack.version;
        put_text(identity.build.visual_pack_hash, pack.sha256);
    }
    return identity;
}

const char* phase_name(NetPhase phase) {
    switch (phase) {
        case NetPhase::Offline: return "offline";
        case NetPhase::Connecting: return "connecting";
        case NetPhase::Handshaking: return "handshaking";
        case NetPhase::Running: return "running";
        case NetPhase::Refused: return "refused";
        case NetPhase::Desynced: return "desynced";
        case NetPhase::TimedOut: return "timed_out";
        case NetPhase::Disconnected: return "disconnected";
        case NetPhase::Failed: return "failed";
    }
    return "unknown";
}

std::string NetMatch::begin(std::unique_ptr<mow::net::Transport> link, const NetSettings& settings) {
    if (attached()) return "a network match is already attached";
    if (!link) return "there is no link";
    if (std::popcount(settings.player_mask) != 2 || settings.player_mask >= (1u << mow::net::kMaxPlayers) ||
        settings.local_player >= mow::net::kMaxPlayers || (settings.player_mask & (1u << settings.local_player)) == 0) {
        return "a network match here is two players, one of them this one";
    }
    if (!(settings.connect_timeout_seconds > 0.0) || !(settings.silence_timeout_seconds > 0.0)) {
        return "the time limits must be positive";
    }
    if (!simulation_.is_running() || simulation_.match_has_started()) {
        return "a network match starts from a world that is built and has run no tick";
    }
    // What both peers need of the world. It is state, so it is in the starting hash they compare.
    WorldSetup setup(simulation_);
    const auto ai_side = static_cast<unsigned>(simulation_.ai_manager().state().faction_id);
    if ((settings.player_mask & (1u << ai_side)) != 0) setup.disable_ai();
    if (!setup.track_players_intelligence(settings.player_mask)) return "intelligence cannot be kept for these players";

    settings_ = settings;
    link_ = std::move(link);
    phase_ = NetPhase::Connecting;
    message_.clear();
    desync_tick_ = 0;
    waiting_for_ = 0;
    connecting_seconds_ = silent_seconds_ = 0.0;
    earlier_sink_ = simulation_.set_order_sink(
        [this](const std::vector<InputCommand>& commands) { return take_orders(commands); });
    if (link_->state() == mow::net::LinkState::Connected) connect_session();
    return {};
}

void NetMatch::leave() {
    if (!attached()) return;
    simulation_.set_order_sink(std::move(earlier_sink_));
    earlier_sink_ = nullptr;
    session_.reset();
    link_->close();
    link_.reset();
    phase_ = NetPhase::Offline;
    message_.clear();
    desync_tick_ = 0;
    waiting_for_ = 0;
}

// An order is the session's or nobody's: before the match runs and after it has stopped it is
// refused, never put in the queue of this machine alone.
bool NetMatch::take_orders(const std::vector<InputCommand>& commands) {
    return phase_ == NetPhase::Running && session_->submit(commands) != 0;
}

void NetMatch::connect_session() {
    mow::net::LockstepConfig config;
    config.local_player = settings_.local_player;
    config.player_mask = settings_.player_mask;
    config.input_delay_ticks = settings_.input_delay_ticks;
    config.hash_interval_ticks = settings_.hash_interval_ticks;
    config.identity = settings_.identity;
    const auto peer = static_cast<std::uint8_t>(std::countr_zero(
        static_cast<std::uint8_t>(settings_.player_mask & ~(1u << settings_.local_player))));
    session_ = std::make_unique<mow::net::LockstepSession>(simulation_, config);
    phase_ = NetPhase::Handshaking;
    if (!session_->add_peer(peer, *link_) || !session_->start()) {
        finish(NetPhase::Failed, session_->failure_reason().empty() ? std::string("the session could not start")
                                                                    : session_->failure_reason());
        return;
    }
    waiting_for_ = static_cast<std::uint8_t>(1u << peer);
    follow_session();
}

void NetMatch::finish(NetPhase phase, std::string message) {
    if (over()) return;
    phase_ = phase;
    message_ = std::move(message);
    // A peer given up is told by the link closing. In every other case the link stays open until
    // the match is left: what we sent last (our hello, or the hash that shows a desync) is what
    // lets the other side say why too.
    if (phase == NetPhase::TimedOut) link_->close();
}

void NetMatch::follow_session() {
    if (!session_ || over()) return;
    switch (session_->state()) {
        case mow::net::SessionState::Idle: break;
        case mow::net::SessionState::Handshaking: phase_ = NetPhase::Handshaking; break;
        case mow::net::SessionState::Running:
            // Waiting to hear who the other player is was not silence in play.
            if (phase_ != NetPhase::Running) silent_seconds_ = 0.0;
            phase_ = NetPhase::Running;
            break;
        case mow::net::SessionState::Refused: finish(NetPhase::Refused, session_->failure_reason()); break;
        case mow::net::SessionState::Desynced:
            if (const auto report = session_->take_desync_report()) desync_tick_ = report->tick;
            finish(NetPhase::Desynced, session_->failure_reason());
            break;
        case mow::net::SessionState::Failed: finish(NetPhase::Failed, session_->failure_reason()); break;
        case mow::net::SessionState::Disconnected: finish(NetPhase::Disconnected, session_->failure_reason()); break;
    }
}

bool NetMatch::run_tick() {
    if (!attached() || over()) return false;
    if (!session_) {
        link_->progress();
        if (link_->state() != mow::net::LinkState::Connected) return false;
        connect_session();
        if (over()) return false;
    }
    const mow::net::AdvanceResult result = session_->advance();
    waiting_for_ = session_->waiting_for();
    follow_session();
    return result == mow::net::AdvanceResult::Advanced;
}

void NetMatch::elapse(double real_seconds, int ticks) {
    if (!attached() || over()) return;
    const double seconds = std::isfinite(real_seconds) && real_seconds > 0.0 ? std::min(real_seconds, kMaxCountedSeconds) : 0.0;
    if (!session_) {
        link_->progress();
        if (link_->state() == mow::net::LinkState::Connected) {
            connect_session();
            return;
        }
        if (link_->state() == mow::net::LinkState::Closed) {
            finish(NetPhase::Disconnected, "the link closed before the connection was made");
            return;
        }
        connecting_seconds_ += seconds;
        if (connecting_seconds_ >= settings_.connect_timeout_seconds) {
            const std::string why = link_->problem();
            finish(NetPhase::TimedOut, "no connection after " + whole_seconds(settings_.connect_timeout_seconds) + ": " +
                                           (why.empty() ? std::string("nobody joined") : why));
        }
        return;
    }
    if (ticks == 0) {
        // No tick was due, or the one due is waiting: what has arrived is still read.
        session_->poll();
        follow_session();
        if (over()) return;
    }
    if (ticks > 0 || waiting_for_ == 0) {
        silent_seconds_ = 0.0;
        return;
    }
    silent_seconds_ += seconds;
    const double limit = phase_ == NetPhase::Handshaking && settings_.handshake_timeout_seconds > 0.0
        ? settings_.handshake_timeout_seconds : settings_.silence_timeout_seconds;
    if (silent_seconds_ >= limit) {
        // Which way the messages stopped is the first thing to know about a stall: what we had
        // heard from the other player, and how far our own orders had been sent.
        std::string detail = " (no hello arrived)";
        if (phase_ != NetPhase::Handshaking) {
            const auto peer = static_cast<std::uint8_t>(std::countr_zero(static_cast<unsigned>(waiting_for_ | 0x80u)));
            detail = " (waiting at tick " + std::to_string(simulation_.simulation_tick() + 1) + "; the last order heard from it was for tick " +
                     std::to_string(session_->heard_through(peer)) + ", ours had been sent through tick " +
                     std::to_string(session_->sealed_through()) + ")";
        }
        finish(NetPhase::TimedOut, players_in(waiting_for_) + " has not answered for " + whole_seconds(limit) + detail);
    }
}

NetStatus NetMatch::status() const {
    NetStatus status;
    status.phase = phase_;
    if (!attached()) return status;
    status.local_player = settings_.local_player;
    status.tick = simulation_.simulation_tick();
    status.confirmed_tick = session_ ? session_->confirmed_tick() : 0;
    status.desync_tick = desync_tick_;
    status.waiting_for = over() ? 0 : waiting_for_;
    status.silent_seconds = phase_ == NetPhase::Running && waiting_for_ != 0 ? silent_seconds_ : 0.0;
    status.silence_limit_seconds = settings_.silence_timeout_seconds;
    status.message = message_;
    if (phase_ == NetPhase::Connecting) {
        status.message = link_->problem().empty() ? std::string("waiting for the connection") : link_->problem();
    } else if (phase_ == NetPhase::Handshaking) {
        status.message = "waiting for " + players_in(waiting_for_);
    } else if (phase_ == NetPhase::Running && waiting_for_ != 0) {
        status.message = "waiting for " + players_in(waiting_for_);
    }
    return status;
}

}  // namespace rts::bridge
