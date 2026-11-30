#pragma once

// A replay: how a match started and every order that came in from outside the AI, with a hash of
// the whole simulation every few ticks. Playing it back means building the same world, feeding the
// same orders on the same ticks, and checking the hashes; a difference is a desync, and the first
// checkpoint that disagrees names the tick it happened in.
//
//   bytes 0..3   the letters "MOWR"
//   u32          format version (kReplayFormatVersion)
//   setup        scenario id (string), map size in km (u32), seed (bool, u64), AI assault (bool),
//                AI style and difficulty overrides (strings, empty = the scenario's own)
//   u32 + ...    the orders: tick, entity, player, type, x, y, extra, in ascending tick
//   u32, u64     the last tick and the hash of the whole simulation there
//   u32 + ...    checkpoints: a tick and a hash, every kReplayCheckpointTicks ticks
//   u64          FNV-1a 64 of every byte above
//
// Versions: 1 the first container (S13d). 2 the checkpoint hashes cover a state without the pacing
// fields (S14a), so a version 1 replay would report a desync that is not one.
//
// 3 the checkpoint hashes cover the fixed-point state of S15. 4 and of S16's pathfinding grids.
// 5 and of S18's tick-counted reloads and shells. 6 and of S19's vision heights.
// 7 to 10 and of the tick counts and amounts of S23b and S24a. 11 and of territorial control's
// numbers (S24b-3). 12 and of the power grid's. 13 and of the ports'. 14 and of the control
// points' and the delivery's. 15 to 17 and of builds', production's and roads'. 18 and of
// transport's. 19 and of fuel shipments'. 20 and of logistics'. 21 and of weapons'. 22 of shells'.
// 23 of the unit data's.
// 24 of the AI's memory. 25 to 28 of sight, the world, the command scale and views. 29 of positions
// and movement.
//
// Little-endian. Another version is refused with both versions in the message. The AI is not
// recorded: it is part of the simulation and runs again, identically, from the same start. So the
// orders kept are the ones that did not come from it (see content/match_replay.hpp).

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "network/types.hpp"
#include "simulation/scenario_definition.hpp"

namespace rts {

inline constexpr uint32_t kReplayFormatVersion = 30;
inline constexpr uint32_t kReplayCheckpointTicks = 100;
// What a replay may ask a player for. A file's checksum says nothing about who made it, so the
// setup is held to what a match could be: a map no larger than this, and no more than a day of
// play (a longer file would simply never finish playing).
inline constexpr uint32_t kMaxReplayMapKm = kLargestTheaterKm;
inline constexpr uint32_t kMaxReplayTicks = 24u * 60u * 60u * 20u;

// A scenario's id is the name of its folder under data/scenarios, so it is letters, digits, '_' and
// '-' and nothing that could lead anywhere else.
bool is_scenario_id(const std::string& id);

struct ReplaySetup {
    std::string scenario_id;
    uint32_t map_size_km = 40;
    bool has_seed = false;       // true: the layout generator starts from `seed`, not the scenario's own
    uint64_t seed = 0;
    bool ai_assault = true;
    std::string ai_doctrine;     // empty: the scenario's own
    std::string ai_difficulty;   // empty: the scenario's own
};

struct ReplayCheckpoint {
    uint32_t tick = 0;
    uint64_t hash = 0;
};

struct Replay {
    ReplaySetup setup;
    std::vector<InputCommand> commands;      // ascending by tick
    uint32_t end_tick = 0;
    uint64_t end_hash = 0;
    std::vector<ReplayCheckpoint> checkpoints;   // ascending by tick, none after end_tick
};

std::vector<uint8_t> replay_to_bytes(const Replay& replay);

// Empty on success, otherwise why the bytes are not a replay this build can play.
std::string replay_from_bytes(std::span<const uint8_t> bytes, Replay& replay);

}  // namespace rts
