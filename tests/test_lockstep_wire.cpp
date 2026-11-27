// The lockstep messages (S26, net/): they round-trip, and nothing that is not exactly a
// message is accepted. The decoder faces another machine, so these tests feed it every
// truncation, lying counts, out-of-range fields and random bytes.
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "mow/net/wire.hpp"
#include "mow/sim/rng.hpp"
#include "test_framework.hpp"

using namespace mow::net;

namespace {

void check(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error(reason);
}

rts::InputCommand sample_command(uint32_t tick, uint8_t player, uint32_t entity) {
    rts::InputCommand command{};
    command.tick_id = tick;
    command.entity_id = entity;
    command.player_id = player;
    command.cmd_type = static_cast<uint8_t>(rts::CommandType::MOVE);
    command.target_x = -12345;
    command.target_y = 321;
    command.extra = 0x80000007u;
    return command;
}

Hello sample_hello() {
    Hello hello;
    hello.build.protocol_version = rts::NETWORK_PROTOCOL_VERSION;
    hello.build.client_version = 0x01020304u;
    hello.build.content_version_major = 5;
    hello.build.content_version_minor = 6;
    hello.build.content_version_patch = 7;
    hello.build.visual_pack_version = 9;
    for (size_t i = 0; i < rts::MAP_HASH_LENGTH; ++i) {
        hello.build.map_hash[i] = static_cast<uint8_t>(i + 1);
        hello.build.visual_pack_id[i] = static_cast<uint8_t>(200 - i);
        hello.build.visual_pack_hash[i] = static_cast<uint8_t>(3 * i);
    }
    for (size_t i = 0; i < kContentHashBytes; ++i) hello.content_hash[i] = static_cast<uint8_t>(255 - i);
    hello.player = 2;
    hello.player_mask = 0b101;
    hello.input_delay_ticks = 4;
    hello.hash_interval_ticks = 20;
    hello.start_tick = 77;
    hello.start_state_hash = 0x1122334455667788ull;
    return hello;
}

CommandBatch sample_batch(size_t count) {
    CommandBatch batch;
    batch.tick = 0x00A1B2C3u;
    batch.player = 1;
    for (size_t i = 0; i < count; ++i) batch.commands.push_back(sample_command(batch.tick, 1, static_cast<uint32_t>(i + 1)));
    return batch;
}

template <typename T>
T decode_as(const std::vector<uint8_t>& bytes) {
    Message message;
    const DecodeError error = decode(bytes, message);
    check(error == DecodeError::None, std::string("a valid message decodes: ") + describe(error));
    check(std::holds_alternative<T>(message), "as the kind it was");
    return std::get<T>(message);
}

DecodeError error_of(const std::vector<uint8_t>& bytes) {
    Message message = StateHash{9, 0, 9};
    const DecodeError error = decode(bytes, message);
    if (error != DecodeError::None) {
        const auto* untouched = std::get_if<StateHash>(&message);
        check(untouched && untouched->tick == 9 && untouched->hash == 9, "a refused message writes nothing");
    }
    return error;
}

std::vector<std::vector<uint8_t>> every_kind() {
    return {encode(sample_hello()), encode(sample_batch(0)), encode(sample_batch(3)),
            encode(StateHash{400, 1, 0xDEADBEEFCAFEF00Dull})};
}

std::vector<uint8_t> encode_any(const Message& message) {
    return std::visit([](const auto& value) { return encode(value); }, message);
}

}  // namespace

TEST(lockstep_wire_messages_round_trip_field_by_field) {
    const Hello hello = sample_hello();
    const Hello back = decode_as<Hello>(encode(hello));
    check(encode(back) == encode(hello), "hello writes back the same bytes");
    check(back.build.client_version == hello.build.client_version && back.build.content_version_patch == 7 &&
              back.content_hash == hello.content_hash && back.player == 2 && back.player_mask == 0b101 &&
              back.input_delay_ticks == 4 && back.hash_interval_ticks == 20 && back.start_tick == 77 &&
              back.start_state_hash == hello.start_state_hash,
          "hello keeps every field");

    const CommandBatch batch = decode_as<CommandBatch>(encode(sample_batch(3)));
    check(batch.tick == 0x00A1B2C3u && batch.player == 1 && batch.commands.size() == 3, "batch header");
    check(batch.commands[2].entity_id == 3 && batch.commands[2].target_x == -12345 && batch.commands[2].target_y == 321 &&
              batch.commands[2].extra == 0x80000007u && batch.commands[2].tick_id == batch.tick,
          "commands keep every field");
    check(decode_as<CommandBatch>(encode(sample_batch(0))).commands.empty(), "an empty batch is a message");

    const StateHash state_hash = decode_as<StateHash>(encode(StateHash{400, 1, 0xDEADBEEFCAFEF00Dull}));
    check(state_hash.tick == 400 && state_hash.player == 1 && state_hash.hash == 0xDEADBEEFCAFEF00Dull, "state hash");
}

TEST(lockstep_wire_byte_layout_is_fixed_little_endian) {
    const std::vector<uint8_t> expected = {
        'M', 'O', 'W', 'N', 1, 0, 3, 0,      // header: version 1, kind 3
        0x04, 0x03, 0x02, 0x01,              // tick
        2, 0, 0, 0,                          // player, reserved
        0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11};
    check(encode(StateHash{0x01020304u, 2, 0x1122334455667788ull}) == expected, "the bytes of a state hash");
    check(encode(sample_batch(kMaxCommandsPerBatch)).size() == kMaxMessageBytes, "a full batch is the longest message");
    check(encode(sample_hello()).size() == kHelloBytes, "hello has one size");
}

TEST(lockstep_wire_rejects_every_truncation_and_any_extra_byte) {
    for (const std::vector<uint8_t>& whole : every_kind()) {
        for (size_t length = 0; length < whole.size(); ++length) {
            // An exact-size copy, so a read past the end is a read past the allocation.
            const std::vector<uint8_t> cut(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(length));
            check(error_of(cut) != DecodeError::None, "truncated to " + std::to_string(length) + " of " + std::to_string(whole.size()));
        }
        auto longer = whole;
        longer.push_back(0);
        check(error_of(longer) != DecodeError::None, "one byte too long");
    }
}

TEST(lockstep_wire_rejects_wrong_headers_counts_and_fields) {
    const auto batch = encode(sample_batch(2));
    const auto changed = [&batch](size_t at, uint8_t value) {
        auto bytes = batch;
        bytes[at] = value;
        return bytes;
    };
    check(error_of(changed(0, 'X')) == DecodeError::BadMagic, "magic");
    std::uint16_t version = 0;
    Message message;
    check(decode(changed(4, 9), message, &version) == DecodeError::VersionMismatch && version == 9, "version is reported");
    check(error_of(changed(6, 0)) == DecodeError::UnknownType, "kind 0");
    check(error_of(changed(6, 4)) == DecodeError::UnknownType, "kind 4");
    check(error_of(changed(7, 1)) == DecodeError::BadField, "reserved header byte");
    check(error_of(changed(12, 3)) == DecodeError::BadField, "player out of range");
    check(error_of(changed(13, 1)) == DecodeError::BadField, "reserved batch byte");
    check(error_of(changed(14, 3)) == DecodeError::BadLength, "a count of three with two commands");
    check(error_of(changed(14, 1)) == DecodeError::BadLength, "a count of one with two commands");
    auto lying = changed(14, 0xFF);
    lying[15] = 0xFF;
    check(error_of(lying) == DecodeError::BadField, "a count of 65535");
    // The first command starts at byte 16: tick, entity, player, type, x, y, extra, two unused.
    check(error_of(changed(16, 0)) == DecodeError::BadField, "a command for another tick");
    check(error_of(changed(24, 0)) == DecodeError::BadField, "a command claiming another player");
    check(error_of(changed(34, 1)) == DecodeError::BadField, "unused command bytes must be zero");
    check(error_of(std::vector<uint8_t>(kMaxMessageBytes + 1, 0)) == DecodeError::BadMagic, "a long run of zeros");
    auto oversized = encode(sample_batch(kMaxCommandsPerBatch));
    oversized.resize(1u << 20);
    check(error_of(oversized) == DecodeError::TooLong, "a megabyte behind a good header");

    const auto hello = encode(sample_hello());
    const auto changed_hello = [&hello](size_t at, uint8_t value) {
        auto bytes = hello;
        bytes[at] = value;
        return bytes;
    };
    const size_t after_record = kHeaderBytes + kHandshakeRecordBytes + kContentHashBytes;
    check(error_of(changed_hello(kHeaderBytes + kHandshakeRecordBytes - 1, 1)) == DecodeError::BadField, "handshake padding");
    check(error_of(changed_hello(after_record, 3)) == DecodeError::BadField, "hello player");
    check(error_of(changed_hello(after_record + 1, 8)) == DecodeError::BadField, "hello player set");
    check(error_of(changed_hello(after_record + 2, 1)) == DecodeError::BadField, "hello reserved");
}

TEST(lockstep_wire_refuses_to_encode_what_it_would_refuse_to_decode) {
    CommandBatch batch = sample_batch(kMaxCommandsPerBatch + 1);
    check(encode(batch).empty(), "too many commands");
    batch = sample_batch(2);
    batch.commands[1].tick_id += 1;
    check(encode(batch).empty(), "a command for another tick");
    batch = sample_batch(2);
    batch.commands[1].player_id = 0;
    check(encode(batch).empty(), "a command for another player");
    batch = sample_batch(0);
    batch.player = kMaxPlayers;
    check(encode(batch).empty(), "a player out of range");
}

TEST(lockstep_wire_survives_random_and_damaged_bytes) {
    mow::sim::Pcg32 random(0x5326, 1);
    const auto kinds = every_kind();
    int accepted = 0;
    for (int round = 0; round < 60000; ++round) {
        std::vector<uint8_t> bytes;
        if (round % 3 == 0) {  // noise
            bytes.resize(random.bounded(400));
            for (uint8_t& byte : bytes) byte = static_cast<uint8_t>(random.next());
        } else {  // a real message with a few bytes damaged, sometimes cut or padded
            bytes = kinds[random.bounded(static_cast<uint32_t>(kinds.size()))];
            for (uint32_t i = 0, n = 1 + random.bounded(4); i < n; ++i) {
                bytes[random.bounded(static_cast<uint32_t>(bytes.size()))] = static_cast<uint8_t>(random.next());
            }
            if (round % 3 == 2) bytes.resize(random.bounded(static_cast<uint32_t>(bytes.size()) + 16));
        }
        Message message;
        if (decode(bytes, message) == DecodeError::None) {
            ++accepted;
            // Whatever is accepted means exactly those bytes: nothing is ignored or repaired.
            check(encode_any(message) == bytes, "an accepted message re-encodes to the same bytes");
        }
    }
    check(accepted > 0, "some damage lands in fields that may hold anything, so the check above ran");
}
