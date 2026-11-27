#pragma once
// The lockstep messages and their bytes. Little-endian, field by field, never a
// struct's memory. decode() trusts nothing: every length and every field range is
// checked, and a message that is not exactly right is refused whole.
//
// Every message starts with the same eight bytes:
//     u32 magic "MOWN"   u16 protocol version   u8 type   u8 zero
// These eight must keep their meaning in every future version, so that two builds
// that cannot talk can still say why.
//
// Command and handshake records reuse the existing codecs in
// sim/src/network/serializer.hpp (the simulation owns the command format).

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <variant>
#include <vector>

#include "network/types.hpp"

namespace mow::net {

inline constexpr std::uint32_t kWireMagic = 0x4E574F4Du;  // the bytes 'M' 'O' 'W' 'N'
// Change this when the layout or the meaning of a lockstep message changes. The command
// layout has its own number, rts::NETWORK_PROTOCOL_VERSION, which Hello also carries.
inline constexpr std::uint16_t kLockstepProtocolVersion = 1;
// The simulation accepts commands for player ids 0, 1 and 2.
inline constexpr std::uint8_t kMaxPlayers = 3;
inline constexpr std::size_t kContentHashBytes = 32;
inline constexpr std::size_t kMaxCommandsPerBatch = rts::MAX_COMMANDS_PER_TICK;

inline constexpr std::size_t kHeaderBytes = 8;
// The legacy handshake record on the wire (serialize_connection_handshake).
inline constexpr std::size_t kHandshakeRecordBytes = sizeof(rts::ConnectionHandshake);
inline constexpr std::size_t kHelloBytes = kHeaderBytes + kHandshakeRecordBytes + kContentHashBytes + 4 + 4 + 4 + 4 + 8;
inline constexpr std::size_t kBatchPrefixBytes = kHeaderBytes + 8;
inline constexpr std::size_t kStateHashBytes = kHeaderBytes + 16;
// The longest message there is: a full command batch. A transport need carry nothing longer.
inline constexpr std::size_t kMaxMessageBytes = kBatchPrefixBytes + kMaxCommandsPerBatch * rts::INPUT_COMMAND_WIRE_SIZE;
static_assert(kHelloBytes <= kMaxMessageBytes);

enum class MessageKind : std::uint8_t { Hello = 1, CommandBatch = 2, StateHash = 3 };

// The first message each way: what this peer is and how it means to play.
struct Hello {
    // Build, map and content versions, and the visual pack, in the record the old
    // handshake already used. build.protocol_version is the command format's version.
    rts::ConnectionHandshake build{};
    // Where the content hash goes. mow_content computes it from step S25 on; until then
    // it is all zero. Peers must agree on it either way.
    std::array<std::uint8_t, kContentHashBytes> content_hash{};
    std::uint8_t player = 0;
    std::uint8_t player_mask = 0;  // bit n set: player n is in the match
    std::uint32_t input_delay_ticks = 0;
    std::uint32_t hash_interval_ticks = 0;
    std::uint32_t start_tick = 0;
    // Simulation::full_state_hash() before the first lockstep tick. Peers that built a
    // different world (scenario, map, seed, data, settings) are refused here.
    std::uint64_t start_state_hash = 0;
};

// One player's orders for one tick. Sent for every tick, empty or not.
struct CommandBatch {
    std::uint32_t tick = 0;
    std::uint8_t player = 0;
    std::vector<rts::InputCommand> commands;  // each carries this tick and this player
};

// The whole-state hash a peer had after running `tick`.
struct StateHash {
    std::uint32_t tick = 0;
    std::uint8_t player = 0;
    std::uint64_t hash = 0;
};

using Message = std::variant<Hello, CommandBatch, StateHash>;

enum class DecodeError : std::uint8_t {
    None,
    TooShort,         // not even a header
    TooLong,          // longer than any message can be
    BadMagic,         // not this protocol at all
    VersionMismatch,  // this protocol, another version
    UnknownType,
    BadLength,        // the length does not match what the message says it holds
    BadField          // a value out of range, or reserved bytes that are not zero
};

const char* describe(DecodeError error);

std::vector<std::uint8_t> encode(const Hello& hello);
// Empty when the batch cannot be sent: too many commands, a bad player, or a command
// that does not carry the batch's tick and player.
std::vector<std::uint8_t> encode(const CommandBatch& batch);
std::vector<std::uint8_t> encode(const StateHash& state_hash);

// `out` is written only on DecodeError::None. On VersionMismatch, `peer_version` (if
// given) receives the version the sender speaks.
DecodeError decode(std::span<const std::uint8_t> bytes, Message& out, std::uint16_t* peer_version = nullptr);

}  // namespace mow::net
