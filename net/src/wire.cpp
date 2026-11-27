#include "mow/net/wire.hpp"

#include <algorithm>
#include <utility>

#include "mow/sim/bytes.hpp"
#include "network/serializer.hpp"

namespace mow::net {

namespace {

using mow::sim::ByteReader;
using mow::sim::ByteWriter;

void put_header(ByteWriter& out, MessageKind kind) {
    out.u32(kWireMagic);
    out.u16(kLockstepProtocolVersion);
    out.u8(static_cast<std::uint8_t>(kind));
    out.u8(0);
}

DecodeError decode_hello(std::span<const std::uint8_t> bytes, Message& out) {
    if (bytes.size() != kHelloBytes) return DecodeError::BadLength;
    Hello hello;
    const auto record = bytes.subspan(kHeaderBytes, kHandshakeRecordBytes);
    if (rts::deserialize_connection_handshake(record.data(), record.size(), hello.build) != kHandshakeRecordBytes) {
        return DecodeError::BadLength;
    }
    for (const std::uint8_t reserved : hello.build.padding) {
        if (reserved != 0) return DecodeError::BadField;
    }
    const auto content = bytes.subspan(kHeaderBytes + kHandshakeRecordBytes, kContentHashBytes);
    std::copy(content.begin(), content.end(), hello.content_hash.begin());
    ByteReader in(bytes.subspan(kHeaderBytes + kHandshakeRecordBytes + kContentHashBytes));
    hello.player = in.u8();
    hello.player_mask = in.u8();
    const std::uint16_t reserved = in.u16();
    hello.input_delay_ticks = in.u32();
    hello.hash_interval_ticks = in.u32();
    hello.start_tick = in.u32();
    hello.start_state_hash = in.u64();
    if (!in.ok() || in.remaining() != 0) return DecodeError::BadLength;
    if (reserved != 0 || hello.player >= kMaxPlayers || hello.player_mask >= (1u << kMaxPlayers)) {
        return DecodeError::BadField;
    }
    out = hello;
    return DecodeError::None;
}

DecodeError decode_batch(std::span<const std::uint8_t> bytes, Message& out) {
    if (bytes.size() < kBatchPrefixBytes) return DecodeError::BadLength;
    ByteReader in(bytes.subspan(kHeaderBytes));
    CommandBatch batch;
    batch.tick = in.u32();
    batch.player = in.u8();
    const std::uint8_t reserved = in.u8();
    const std::uint16_t count = in.u16();
    if (reserved != 0 || batch.player >= kMaxPlayers || count > kMaxCommandsPerBatch) return DecodeError::BadField;
    // The length must be exactly what the count promises: checked before a byte of any
    // command is read, so a lying count never reads or allocates past the message.
    if (bytes.size() != kBatchPrefixBytes + static_cast<std::size_t>(count) * rts::INPUT_COMMAND_WIRE_SIZE) {
        return DecodeError::BadLength;
    }
    batch.commands.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        const auto record = bytes.subspan(kBatchPrefixBytes + index * rts::INPUT_COMMAND_WIRE_SIZE,
                                          rts::INPUT_COMMAND_WIRE_SIZE);
        rts::InputCommand command{};
        if (rts::deserialize_input_command(record.data(), record.size(), command) != rts::INPUT_COMMAND_WIRE_SIZE) {
            return DecodeError::BadLength;
        }
        // The codec's last two bytes are unused and always written as zero.
        if (record[18] != 0 || record[19] != 0) return DecodeError::BadField;
        if (command.tick_id != batch.tick || command.player_id != batch.player) return DecodeError::BadField;
        batch.commands.push_back(command);
    }
    out = std::move(batch);
    return DecodeError::None;
}

DecodeError decode_state_hash(std::span<const std::uint8_t> bytes, Message& out) {
    if (bytes.size() != kStateHashBytes) return DecodeError::BadLength;
    ByteReader in(bytes.subspan(kHeaderBytes));
    StateHash state_hash;
    state_hash.tick = in.u32();
    state_hash.player = in.u8();
    const std::uint8_t reserved_byte = in.u8();
    const std::uint16_t reserved_word = in.u16();
    state_hash.hash = in.u64();
    if (!in.ok() || in.remaining() != 0) return DecodeError::BadLength;
    if (reserved_byte != 0 || reserved_word != 0 || state_hash.player >= kMaxPlayers) return DecodeError::BadField;
    out = state_hash;
    return DecodeError::None;
}

}  // namespace

const char* describe(DecodeError error) {
    switch (error) {
        case DecodeError::None: return "no error";
        case DecodeError::TooShort: return "message shorter than its header";
        case DecodeError::TooLong: return "message longer than any lockstep message";
        case DecodeError::BadMagic: return "not a lockstep message";
        case DecodeError::VersionMismatch: return "lockstep protocol version differs";
        case DecodeError::UnknownType: return "unknown message type";
        case DecodeError::BadLength: return "wrong length for its contents";
        case DecodeError::BadField: return "field out of range";
    }
    return "unknown decode error";
}

std::vector<std::uint8_t> encode(const Hello& hello) {
    ByteWriter out;
    put_header(out, MessageKind::Hello);
    std::array<std::uint8_t, kHandshakeRecordBytes> record{};
    rts::serialize_connection_handshake(hello.build, record.data(), record.size());
    out.bytes(record);
    out.bytes(hello.content_hash);
    out.u8(hello.player);
    out.u8(hello.player_mask);
    out.u16(0);
    out.u32(hello.input_delay_ticks);
    out.u32(hello.hash_interval_ticks);
    out.u32(hello.start_tick);
    out.u64(hello.start_state_hash);
    return out.data();
}

std::vector<std::uint8_t> encode(const CommandBatch& batch) {
    if (batch.player >= kMaxPlayers || batch.commands.size() > kMaxCommandsPerBatch) return {};
    ByteWriter out;
    put_header(out, MessageKind::CommandBatch);
    out.u32(batch.tick);
    out.u8(batch.player);
    out.u8(0);
    out.u16(static_cast<std::uint16_t>(batch.commands.size()));
    for (const rts::InputCommand& command : batch.commands) {
        if (command.tick_id != batch.tick || command.player_id != batch.player) return {};
        std::array<std::uint8_t, rts::INPUT_COMMAND_WIRE_SIZE> record{};
        rts::serialize_input_command(command, record.data(), record.size());
        out.bytes(record);
    }
    return out.data();
}

std::vector<std::uint8_t> encode(const StateHash& state_hash) {
    ByteWriter out;
    put_header(out, MessageKind::StateHash);
    out.u32(state_hash.tick);
    out.u8(state_hash.player);
    out.u8(0);
    out.u16(0);
    out.u64(state_hash.hash);
    return out.data();
}

DecodeError decode(std::span<const std::uint8_t> bytes, Message& out, std::uint16_t* peer_version) {
    if (bytes.size() < kHeaderBytes) return DecodeError::TooShort;
    ByteReader in(bytes.first(kHeaderBytes));
    const std::uint32_t magic = in.u32();
    const std::uint16_t version = in.u16();
    const std::uint8_t kind = in.u8();
    const std::uint8_t reserved = in.u8();
    if (magic != kWireMagic) return DecodeError::BadMagic;
    // Before the length limit: another version may well have longer messages.
    if (version != kLockstepProtocolVersion) {
        if (peer_version) *peer_version = version;
        return DecodeError::VersionMismatch;
    }
    if (bytes.size() > kMaxMessageBytes) return DecodeError::TooLong;
    if (reserved != 0) return DecodeError::BadField;
    switch (static_cast<MessageKind>(kind)) {
        case MessageKind::Hello: return decode_hello(bytes, out);
        case MessageKind::CommandBatch: return decode_batch(bytes, out);
        case MessageKind::StateHash: return decode_state_hash(bytes, out);
    }
    return DecodeError::UnknownType;
}

}  // namespace mow::net
