#pragma once
// The lobby: what two players agree on over a link before either builds the match's
// world. Names, the host's settings and who is ready. Nothing here enters the
// simulation; when the lobby has started, both sides build the world from the
// settings and hand the same link to a LockstepSession, whose handshake then checks
// that the two worlds really are the same.
//
// Messages start with their own magic, so neither can be taken for a lockstep one.
// Little-endian, field by field. decode_lobby() trusts nothing.
//
//     u32 magic "MOWL"   u16 lobby version   u8 type   u8 zero
//     Greeting   u32 build version, u8 name length, name (UTF-8)
//     Settings   u32 revision, u16 map size (km), u8 input delay (ticks), u8 zero
//     Ready      u32 revision, u8 ready (0 or 1)
//     Start      u32 revision
//     StartAck   u32 revision
//     Ping       nothing
//     Leave      nothing
//
// Order of a lobby: each side sends its Greeting at once. The host answers a good
// Greeting with its Settings, and sends them again, under a new revision, whenever it
// changes them; that clears both Ready marks. Ready names the revision it agrees to,
// so an answer to old settings counts for nothing. With both ready the host sends
// Start; the joiner answers StartAck and sends nothing more; the host, on StartAck,
// has finished too.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "mow/net/transport.hpp"

namespace mow::net {

inline constexpr std::uint32_t kLobbyMagic = 0x4C574F4Du;  // the bytes 'M' 'O' 'W' 'L'
inline constexpr std::uint16_t kLobbyProtocolVersion = 1;
inline constexpr std::size_t kLobbyHeaderBytes = 8;
inline constexpr std::size_t kMaxLobbyNameBytes = 24;
inline constexpr std::size_t kMaxLobbyMessageBytes = kLobbyHeaderBytes + 4 + 1 + kMaxLobbyNameBytes;
inline constexpr std::uint16_t kMaxLobbyMapKm = 200;
inline constexpr std::uint8_t kMaxLobbyDelayTicks = 20;
// Milliseconds, counted from what the caller says has passed.
inline constexpr std::uint32_t kLobbyPingEveryMs = 2000;
inline constexpr std::uint32_t kLobbyConnectLimitMs = 120000;
inline constexpr std::uint32_t kLobbySilenceLimitMs = 15000;

enum class LobbyMessageType : std::uint8_t { Greeting = 1, Settings = 2, Ready = 3, Start = 4, StartAck = 5, Ping = 6, Leave = 7 };

struct LobbySettings {
    std::uint16_t map_size_km = 40;
    std::uint8_t input_delay_ticks = 3;
    bool operator==(const LobbySettings&) const = default;
};

struct LobbyMessage {
    LobbyMessageType type = LobbyMessageType::Ping;
    std::uint32_t build_version = 0;  // Greeting
    std::string name;                 // Greeting
    std::uint32_t revision = 0;       // Settings, Ready, Start, StartAck
    LobbySettings settings;           // Settings
    bool ready = false;               // Ready
};

bool valid_lobby_settings(const LobbySettings& settings);
// 1 to kMaxLobbyNameBytes bytes of well-formed UTF-8 with no control characters.
bool valid_lobby_name(std::string_view name);
// Whether these bytes claim to be a lobby message of any version.
bool is_lobby_message(std::span<const std::uint8_t> bytes);
// Empty when the message cannot be sent (a bad name or bad settings).
std::vector<std::uint8_t> encode_lobby(const LobbyMessage& message);
// `out` is written only when the answer is true.
bool decode_lobby(std::span<const std::uint8_t> bytes, LobbyMessage& out);

enum class LobbyState : std::uint8_t {
    Connecting,  // the link is not up yet
    Greeting,    // waiting for the other side to say who it is
    Open,        // both here; settings and Ready
    Starting,    // the host has sent Start and waits for the answer
    Started,     // agreed: build the world and attach the match. Final.
    Closed       // over; see end() and message(). Final.
};

enum class LobbyEnd : std::uint8_t { None, Left, Disconnected, TimedOut, Refused, Failed };

const char* lobby_state_name(LobbyState state);
const char* lobby_end_name(LobbyEnd end);

struct LobbyConfig {
    bool host = false;
    std::string name;
    std::uint32_t build_version = 0;
    LobbySettings settings;  // the host's first choice; ignored by a joiner
};

class Lobby {
public:
    // The link must outlive the lobby. A bad name or bad host settings close it at once.
    Lobby(Transport& link, LobbyConfig config);

    // Once a frame: moves the connection along, reads what has arrived and keeps time.
    void update(std::uint32_t elapsed_ms);

    // Host, while Open. A change clears both Ready marks. False if refused.
    bool set_settings(const LobbySettings& settings);
    // Either side, while Open.
    bool set_ready(bool ready);
    // Host, while Open with both ready.
    bool start();
    // Tells the other side and closes the link. Nothing after Started.
    void leave();

    bool can_start() const { return config_.host && state_ == LobbyState::Open && local_ready_ && peer_ready_; }
    bool is_host() const { return config_.host; }
    LobbyState state() const { return state_; }
    LobbyEnd end() const { return end_; }
    // Why it closed, or what it is waiting for.
    const std::string& message() const { return message_; }
    const LobbySettings& settings() const { return settings_; }
    // False until the settings shown are the host's own.
    bool has_settings() const { return config_.host || revision_ != 0; }
    const std::string& local_name() const { return config_.name; }
    const std::string& peer_name() const { return peer_name_; }
    bool local_ready() const { return local_ready_; }
    bool peer_ready() const { return peer_ready_; }
    // After Started: messages that arrived but were not the lobby's (the match's first,
    // if the link reordered them). Hand them on with the link.
    std::vector<std::vector<std::uint8_t>> take_held();

private:
    bool over() const { return state_ == LobbyState::Started || state_ == LobbyState::Closed; }
    bool send(const LobbyMessage& message);
    void send_settings();
    void on_message(const LobbyMessage& message);
    void close(LobbyEnd end, std::string why);
    void protocol_error(const char* what);

    Transport& link_;
    LobbyConfig config_;
    LobbySettings settings_;
    LobbyState state_ = LobbyState::Connecting;
    LobbyEnd end_ = LobbyEnd::None;
    std::string message_;
    std::string peer_name_;
    std::uint32_t revision_ = 0;
    bool local_ready_ = false;
    bool peer_ready_ = false;
    std::uint32_t connecting_ms_ = 0;
    std::uint32_t silent_ms_ = 0;
    std::uint32_t since_ping_ms_ = 0;
    std::vector<std::vector<std::uint8_t>> held_;
};

// A link that hands out `held` first and drops stray lobby messages: what a lockstep
// session is given once its lobby has started. Owns the link.
std::unique_ptr<Transport> after_lobby(std::unique_ptr<Transport> link, std::vector<std::vector<std::uint8_t>> held);

}  // namespace mow::net
