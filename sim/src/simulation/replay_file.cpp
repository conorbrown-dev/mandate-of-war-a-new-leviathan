#include "simulation/replay_file.hpp"

#include "mow/sim/bytes.hpp"
#include "mow/sim/hash.hpp"
#include "util/state_io.hpp"

namespace rts {

namespace {

constexpr uint8_t kMagic[4] = {'M', 'O', 'W', 'R'};
constexpr size_t kMaxText = 256;     // a scenario id or a style name is short; refuse a header that says otherwise
constexpr size_t kCommandBytes = 18;

uint64_t hash_of(std::span<const uint8_t> bytes) {
    mow::sim::Fnv1a64 hash;
    hash.bytes(bytes);
    return hash.digest();
}

bool get_text(mow::sim::ByteReader& in, std::string& text) {
    return state_io::get_string(in, text) && text.size() <= kMaxText;
}

}  // namespace

bool is_scenario_id(const std::string& id) {
    if (id.empty() || id.size() > kMaxText) return false;
    for (const char c : id) {
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!plain) return false;
    }
    return true;
}

std::vector<uint8_t> replay_to_bytes(const Replay& replay) {
    mow::sim::ByteWriter out;
    for (const uint8_t letter : kMagic) out.u8(letter);
    out.u32(kReplayFormatVersion);
    state_io::put_string(out, replay.setup.scenario_id);
    out.u32(replay.setup.map_size_km);
    out.boolean(replay.setup.has_seed);
    out.u64(replay.setup.seed);
    out.boolean(replay.setup.ai_assault);
    state_io::put_string(out, replay.setup.ai_doctrine);
    state_io::put_string(out, replay.setup.ai_difficulty);
    out.u32(static_cast<uint32_t>(replay.commands.size()));
    for (const InputCommand& command : replay.commands) {
        out.u32(command.tick_id);
        out.u32(command.entity_id);
        out.u8(command.player_id);
        out.u8(command.cmd_type);
        out.u16(static_cast<uint16_t>(command.target_x));
        out.u16(static_cast<uint16_t>(command.target_y));
        out.u32(command.extra);
    }
    out.u32(replay.end_tick);
    out.u64(replay.end_hash);
    out.u32(static_cast<uint32_t>(replay.checkpoints.size()));
    for (const ReplayCheckpoint& checkpoint : replay.checkpoints) {
        out.u32(checkpoint.tick);
        out.u64(checkpoint.hash);
    }
    out.u64(hash_of(out.data()));
    return out.data();
}

std::string replay_from_bytes(std::span<const uint8_t> bytes, Replay& replay) {
    constexpr size_t kMinimum = 4 + 4 + 8;   // signature, version, checksum
    if (bytes.size() < kMinimum) return "this is not a replay (too short)";
    mow::sim::ByteReader signature(bytes);
    for (const uint8_t letter : kMagic) {
        if (signature.u8() != letter) return "this is not a replay (wrong file signature)";
    }
    const uint32_t version = signature.u32();
    if (version != kReplayFormatVersion) {
        return "this replay is format version " + std::to_string(version) + " and this build plays version " +
               std::to_string(kReplayFormatVersion) + "; it cannot be played";
    }
    const std::span<const uint8_t> body = bytes.first(bytes.size() - 8);
    mow::sim::ByteReader tail(bytes.last(8));
    if (tail.u64() != hash_of(body)) return "the replay is damaged: its checksum does not match";

    Replay parsed;
    mow::sim::ByteReader in(body.subspan(8));
    if (!get_text(in, parsed.setup.scenario_id)) return "the replay is damaged: its scenario name is unreadable";
    parsed.setup.map_size_km = in.u32();
    parsed.setup.has_seed = in.boolean();
    parsed.setup.seed = in.u64();
    parsed.setup.ai_assault = in.boolean();
    if (!get_text(in, parsed.setup.ai_doctrine) || !get_text(in, parsed.setup.ai_difficulty)) {
        return "the replay is damaged: its AI settings are unreadable";
    }
    // The checksum only says the file arrived as it was made. What the setup asks a player to
    // build is checked for itself.
    if (!is_scenario_id(parsed.setup.scenario_id)) return "the replay is damaged: its scenario name is no scenario's";
    if (parsed.setup.map_size_km == 0 || parsed.setup.map_size_km > kMaxReplayMapKm) {
        return "this replay asks for a map " + std::to_string(parsed.setup.map_size_km) + " km wide; a match has one of 1 to " +
               std::to_string(kMaxReplayMapKm) + " km";
    }
    const uint32_t commands = in.u32();
    if (!state_io::plausible(in, commands, kCommandBytes)) return "the replay is damaged: it claims more orders than it holds";
    uint32_t previous_tick = 0;
    for (uint32_t i = 0; i < commands; ++i) {
        InputCommand command{};
        command.tick_id = in.u32();
        command.entity_id = in.u32();
        command.player_id = in.u8();
        command.cmd_type = in.u8();
        command.target_x = static_cast<int16_t>(in.u16());
        command.target_y = static_cast<int16_t>(in.u16());
        command.extra = in.u32();
        if (!in.ok() || command.tick_id < previous_tick) return "the replay is damaged: its orders are out of order";
        previous_tick = command.tick_id;
        parsed.commands.push_back(command);
    }
    parsed.end_tick = in.u32();
    parsed.end_hash = in.u64();
    if (parsed.end_tick > kMaxReplayTicks) {
        return "this replay says it runs to tick " + std::to_string(parsed.end_tick) + "; the longest that is played ends at tick " +
               std::to_string(kMaxReplayTicks);
    }
    const uint32_t checkpoints = in.u32();
    if (!state_io::plausible(in, checkpoints, 12)) return "the replay is damaged: it claims more checkpoints than it holds";
    uint32_t last = 0;
    for (uint32_t i = 0; i < checkpoints; ++i) {
        ReplayCheckpoint checkpoint;
        checkpoint.tick = in.u32();
        checkpoint.hash = in.u64();
        if (!in.ok() || (i > 0 && checkpoint.tick <= last) || checkpoint.tick > parsed.end_tick) {
            return "the replay is damaged: its checkpoints are out of order";
        }
        last = checkpoint.tick;
        parsed.checkpoints.push_back(checkpoint);
    }
    if (!in.ok() || in.remaining() != 0) return "the replay is damaged: it is the wrong length for what it says";
    if (parsed.commands.size() != 0 && parsed.commands.back().tick_id > parsed.end_tick) {
        return "the replay is damaged: it has orders after its last tick";
    }
    replay = std::move(parsed);
    return {};
}

}  // namespace rts
