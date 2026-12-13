#include "mow/net/lobby.hpp"

#include <algorithm>
#include <deque>
#include <utility>

#include "mow/sim/bytes.hpp"

namespace mow::net {

namespace {

using mow::sim::ByteReader;
using mow::sim::ByteWriter;

// More held messages than a match could send before its first tick: a peer doing
// otherwise is not speaking this protocol.
constexpr std::size_t kMaxHeld = 64;
// Messages read in one update, so that a flood cannot hold a frame.
constexpr int kMaxReadsPerUpdate = 64;
// A caller's elapsed time is counted up to this much at once.
constexpr std::uint32_t kMaxElapsedMs = 1000;

std::uint32_t first_word(std::span<const std::uint8_t> bytes) {
    ByteReader in(bytes);
    return in.u32();
}

}  // namespace

bool valid_lobby_settings(const LobbySettings& settings) {
    return settings.map_size_km >= 1 && settings.map_size_km <= kMaxLobbyMapKm && settings.input_delay_ticks >= 1 &&
           settings.input_delay_ticks <= kMaxLobbyDelayTicks;
}

bool valid_lobby_name(std::string_view name) {
    if (name.empty() || name.size() > kMaxLobbyNameBytes) return false;
    std::size_t at = 0;
    while (at < name.size()) {
        const auto first = static_cast<std::uint8_t>(name[at]);
        std::size_t extra = 0;
        std::uint32_t code = 0;
        std::uint32_t lowest = 0;
        if (first < 0x80u) {
            code = first;
        } else if ((first & 0xE0u) == 0xC0u) {
            extra = 1;
            code = first & 0x1Fu;
            lowest = 0x80u;
        } else if ((first & 0xF0u) == 0xE0u) {
            extra = 2;
            code = first & 0x0Fu;
            lowest = 0x800u;
        } else if ((first & 0xF8u) == 0xF0u) {
            extra = 3;
            code = first & 0x07u;
            lowest = 0x10000u;
        } else {
            return false;
        }
        if (name.size() - at - 1 < extra) return false;
        for (std::size_t next = 1; next <= extra; ++next) {
            const auto byte = static_cast<std::uint8_t>(name[at + next]);
            if ((byte & 0xC0u) != 0x80u) return false;
            code = (code << 6) | (byte & 0x3Fu);
        }
        // No overlong form, no surrogate, nothing past the last code point, no controls.
        if (code < lowest || code > 0x10FFFFu || (code >= 0xD800u && code <= 0xDFFFu)) return false;
        if (code < 0x20u || (code >= 0x7Fu && code <= 0x9Fu)) return false;
        at += 1 + extra;
    }
    return true;
}

bool is_lobby_message(std::span<const std::uint8_t> bytes) {
    return bytes.size() >= 4 && first_word(bytes) == kLobbyMagic;
}

std::vector<std::uint8_t> encode_lobby(const LobbyMessage& message) {
    ByteWriter out;
    out.u32(kLobbyMagic);
    out.u16(kLobbyProtocolVersion);
    out.u8(static_cast<std::uint8_t>(message.type));
    out.u8(0);
    switch (message.type) {
        case LobbyMessageType::Greeting:
            if (!valid_lobby_name(message.name)) return {};
            out.u32(message.build_version);
            out.u8(static_cast<std::uint8_t>(message.name.size()));
            for (const char c : message.name) out.u8(static_cast<std::uint8_t>(c));
            break;
        case LobbyMessageType::Settings:
            if (message.revision == 0 || !valid_lobby_settings(message.settings)) return {};
            out.u32(message.revision);
            out.u16(message.settings.map_size_km);
            out.u8(message.settings.input_delay_ticks);
            out.u8(0);
            break;
        case LobbyMessageType::Ready:
            if (message.revision == 0) return {};
            out.u32(message.revision);
            out.boolean(message.ready);
            break;
        case LobbyMessageType::Start:
        case LobbyMessageType::StartAck:
            if (message.revision == 0) return {};
            out.u32(message.revision);
            break;
        case LobbyMessageType::Ping:
        case LobbyMessageType::Leave:
            break;
        default:
            return {};
    }
    return out.data();
}

bool decode_lobby(std::span<const std::uint8_t> bytes, LobbyMessage& out) {
    if (bytes.size() < kLobbyHeaderBytes || bytes.size() > kMaxLobbyMessageBytes) return false;
    ByteReader in(bytes);
    if (in.u32() != kLobbyMagic || in.u16() != kLobbyProtocolVersion) return false;
    const std::uint8_t type = in.u8();
    if (in.u8() != 0) return false;
    if (type < static_cast<std::uint8_t>(LobbyMessageType::Greeting) || type > static_cast<std::uint8_t>(LobbyMessageType::Leave)) {
        return false;
    }
    LobbyMessage message;
    message.type = static_cast<LobbyMessageType>(type);
    switch (message.type) {
        case LobbyMessageType::Greeting: {
            message.build_version = in.u32();
            const std::uint8_t length = in.u8();
            if (!in.ok() || length != in.remaining()) return false;
            for (std::uint8_t i = 0; i < length; ++i) message.name.push_back(static_cast<char>(in.u8()));
            if (!valid_lobby_name(message.name)) return false;
            break;
        }
        case LobbyMessageType::Settings: {
            message.revision = in.u32();
            message.settings.map_size_km = in.u16();
            message.settings.input_delay_ticks = in.u8();
            const std::uint8_t reserved = in.u8();
            if (reserved != 0 || message.revision == 0 || !valid_lobby_settings(message.settings)) return false;
            break;
        }
        case LobbyMessageType::Ready: {
            message.revision = in.u32();
            const std::uint8_t ready = in.u8();
            if (ready > 1 || message.revision == 0) return false;
            message.ready = ready == 1;
            break;
        }
        case LobbyMessageType::Start:
        case LobbyMessageType::StartAck:
            message.revision = in.u32();
            if (message.revision == 0) return false;
            break;
        case LobbyMessageType::Ping:
        case LobbyMessageType::Leave:
            break;
    }
    if (!in.ok() || in.remaining() != 0) return false;
    out = std::move(message);
    return true;
}

const char* lobby_state_name(LobbyState state) {
    switch (state) {
        case LobbyState::Connecting: return "connecting";
        case LobbyState::Greeting: return "greeting";
        case LobbyState::Open: return "open";
        case LobbyState::Starting: return "starting";
        case LobbyState::Started: return "started";
        case LobbyState::Closed: return "closed";
    }
    return "unknown";
}

const char* lobby_end_name(LobbyEnd end) {
    switch (end) {
        case LobbyEnd::None: return "none";
        case LobbyEnd::Left: return "left";
        case LobbyEnd::Disconnected: return "disconnected";
        case LobbyEnd::TimedOut: return "timed_out";
        case LobbyEnd::Refused: return "refused";
        case LobbyEnd::Failed: return "failed";
    }
    return "unknown";
}

Lobby::Lobby(Transport& link, LobbyConfig config)
    : link_(link), config_(std::move(config)), settings_(config_.host ? config_.settings : LobbySettings{}) {
    if (!valid_lobby_name(config_.name)) {
        close(LobbyEnd::Failed, "that name cannot be used");
    } else if (config_.host && !valid_lobby_settings(config_.settings)) {
        close(LobbyEnd::Failed, "those match settings cannot be used");
    } else {
        if (config_.host) revision_ = 1;
        message_ = config_.host ? "waiting for a player to join" : "connecting to the host";
    }
}

void Lobby::update(std::uint32_t elapsed_ms) {
    if (over()) return;
    const std::uint32_t elapsed = std::min(elapsed_ms, kMaxElapsedMs);
    if (state_ == LobbyState::Connecting) {
        link_.progress();
        if (link_.state() == LinkState::Closed) {
            close(LobbyEnd::Disconnected, "the link closed before the connection was made");
            return;
        }
        if (link_.state() != LinkState::Connected) {
            connecting_ms_ += elapsed;
            const std::string problem = link_.problem();
            if (!problem.empty()) message_ = problem;
            if (connecting_ms_ >= kLobbyConnectLimitMs) {
                close(LobbyEnd::TimedOut, problem.empty() ? std::string("nobody joined in time") : problem);
            }
            return;
        }
        state_ = LobbyState::Greeting;
        message_ = "waiting for the other player";
        LobbyMessage greeting;
        greeting.type = LobbyMessageType::Greeting;
        greeting.build_version = config_.build_version;
        greeting.name = config_.name;
        if (!send(greeting)) return;
    }
    std::vector<std::uint8_t> bytes;
    for (int reads = 0; reads < kMaxReadsPerUpdate && !over() && link_.receive(bytes); ++reads) {
        silent_ms_ = 0;
        if (!is_lobby_message(bytes)) {
            if (held_.size() >= kMaxHeld) {
                protocol_error("too many messages that are not the lobby's");
                return;
            }
            held_.push_back(bytes);
            continue;
        }
        ByteReader header(bytes);
        header.u32();
        if (bytes.size() >= kLobbyHeaderBytes && header.u16() != kLobbyProtocolVersion) {
            close(LobbyEnd::Refused, "the other player's game is a different version");
            return;
        }
        LobbyMessage message;
        if (!decode_lobby(bytes, message)) {
            protocol_error("a damaged lobby message");
            return;
        }
        on_message(message);
    }
    if (over()) return;
    if (link_.state() == LinkState::Closed) {
        close(LobbyEnd::Disconnected, "the connection to the other player was lost");
        return;
    }
    silent_ms_ += elapsed;
    if (silent_ms_ >= kLobbySilenceLimitMs) {
        close(LobbyEnd::TimedOut, "the other player stopped responding");
        return;
    }
    since_ping_ms_ += elapsed;
    if (since_ping_ms_ >= kLobbyPingEveryMs) {
        since_ping_ms_ = 0;
        LobbyMessage ping;
        ping.type = LobbyMessageType::Ping;
        send(ping);
    }
}

void Lobby::on_message(const LobbyMessage& message) {
    switch (message.type) {
        case LobbyMessageType::Greeting:
            if (state_ != LobbyState::Greeting) {
                protocol_error("a second greeting");
                return;
            }
            if (message.build_version != config_.build_version) {
                close(LobbyEnd::Refused, "the two games are different versions; both players need the same copy");
                return;
            }
            peer_name_ = message.name;
            state_ = LobbyState::Open;
            message_.clear();
            if (config_.host) send_settings();
            return;
        case LobbyMessageType::Settings:
            if (config_.host || state_ != LobbyState::Open || message.revision <= revision_) {
                protocol_error("settings that were not expected");
                return;
            }
            revision_ = message.revision;
            settings_ = message.settings;
            local_ready_ = peer_ready_ = false;
            return;
        case LobbyMessageType::Ready:
            // While Starting, a change of mind that crossed our Start: the start stands.
            if (state_ == LobbyState::Starting) return;
            if (state_ != LobbyState::Open || message.revision > revision_) {
                protocol_error("a Ready that was not expected");
                return;
            }
            if (message.revision == revision_) peer_ready_ = message.ready;
            return;
        case LobbyMessageType::Start: {
            if (config_.host || state_ != LobbyState::Open || message.revision != revision_ || revision_ == 0) {
                protocol_error("a start that was not expected");
                return;
            }
            LobbyMessage ack;
            ack.type = LobbyMessageType::StartAck;
            ack.revision = revision_;
            if (!send(ack)) return;
            local_ready_ = peer_ready_ = true;
            state_ = LobbyState::Started;
            message_.clear();
            return;
        }
        case LobbyMessageType::StartAck:
            if (!config_.host || state_ != LobbyState::Starting || message.revision != revision_) {
                protocol_error("a start answer that was not expected");
                return;
            }
            state_ = LobbyState::Started;
            message_.clear();
            return;
        case LobbyMessageType::Ping:
            return;
        case LobbyMessageType::Leave:
            close(LobbyEnd::Left, config_.host ? "the player left the lobby" : "the host closed the lobby");
            return;
    }
}

bool Lobby::set_settings(const LobbySettings& settings) {
    if (!config_.host || over() || state_ == LobbyState::Starting || !valid_lobby_settings(settings)) return false;
    if (settings == settings_) return true;
    settings_ = settings;
    ++revision_;
    local_ready_ = peer_ready_ = false;
    // Before the other player is here there is nobody to tell: the greeting's answer will.
    if (state_ == LobbyState::Open) send_settings();
    return true;
}

bool Lobby::set_ready(bool ready) {
    if (state_ != LobbyState::Open || !has_settings()) return false;
    if (ready == local_ready_) return true;
    LobbyMessage message;
    message.type = LobbyMessageType::Ready;
    message.revision = revision_;
    message.ready = ready;
    if (!send(message)) return false;
    local_ready_ = ready;
    return true;
}

bool Lobby::start() {
    if (!can_start()) return false;
    LobbyMessage message;
    message.type = LobbyMessageType::Start;
    message.revision = revision_;
    if (!send(message)) return false;
    state_ = LobbyState::Starting;
    message_ = "starting";
    return true;
}

void Lobby::leave() {
    if (over()) return;
    if (link_.state() == LinkState::Connected) {
        LobbyMessage message;
        message.type = LobbyMessageType::Leave;
        link_.send(encode_lobby(message));
    }
    close(LobbyEnd::Left, "you left the lobby");
}

std::vector<std::vector<std::uint8_t>> Lobby::take_held() { return std::exchange(held_, {}); }

bool Lobby::send(const LobbyMessage& message) {
    if (link_.send(encode_lobby(message))) return true;
    close(LobbyEnd::Disconnected, "the connection to the other player was lost");
    return false;
}

void Lobby::send_settings() {
    LobbyMessage message;
    message.type = LobbyMessageType::Settings;
    message.revision = revision_;
    message.settings = settings_;
    send(message);
}

void Lobby::close(LobbyEnd end, std::string why) {
    if (over()) return;
    state_ = LobbyState::Closed;
    end_ = end;
    message_ = std::move(why);
    link_.close();
}

void Lobby::protocol_error(const char* what) {
    close(LobbyEnd::Failed, std::string("the other player sent ") + what);
}

namespace {

class AfterLobby final : public Transport {
public:
    AfterLobby(std::unique_ptr<Transport> link, std::vector<std::vector<std::uint8_t>> held)
        : link_(std::move(link)), held_(std::make_move_iterator(held.begin()), std::make_move_iterator(held.end())) {}

    LinkState state() const override { return link_->state(); }
    void progress() override { link_->progress(); }
    std::string problem() const override { return link_->problem(); }
    bool send(std::span<const std::uint8_t> message) override { return link_->send(message); }
    bool receive(std::vector<std::uint8_t>& message) override {
        if (!held_.empty()) {
            message = std::move(held_.front());
            held_.pop_front();
            return true;
        }
        for (int reads = 0; reads < kMaxReadsPerUpdate && link_->receive(message); ++reads) {
            if (!is_lobby_message(message)) return true;
        }
        return false;
    }
    void close() override { link_->close(); }

private:
    std::unique_ptr<Transport> link_;
    std::deque<std::vector<std::uint8_t>> held_;
};

}  // namespace

std::unique_ptr<Transport> after_lobby(std::unique_ptr<Transport> link, std::vector<std::vector<std::uint8_t>> held) {
    return std::make_unique<AfterLobby>(std::move(link), std::move(held));
}

}  // namespace mow::net
