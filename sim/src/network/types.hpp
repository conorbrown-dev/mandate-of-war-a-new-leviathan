#pragma once

// The command, the one thing a player sends into a match (the simulation owns its layout; the
// codec is network/serializer.hpp), and the record of what a build is that mow_net's hello
// carries. Positions in a command are whole steps at the simulation's command scale
// (Simulation::encode_command_steps).

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "ecs/entity.hpp"

namespace rts {

// Version 2 assigns signed centiunit semantics to InputCommand target coordinates.
constexpr uint32_t NETWORK_PROTOCOL_VERSION = 4;
// Also the most units one order can name: each takes a command of its own, and a formation is
// only made from commands that run in the same tick.
constexpr uint32_t MAX_COMMANDS_PER_TICK = 4096;

constexpr size_t MAP_HASH_LENGTH = 64;
constexpr size_t VISUAL_PACK_ID_LENGTH = 64;
constexpr size_t VISUAL_PACK_HASH_LENGTH = 64;

enum class CommandType : uint8_t {
    MOVE = 0,
    ATTACK = 1,
    STOP = 2,
    BUILD = 3,
    HARVEST = 4,
    RETURN = 5,
    DEFEND = 6,
    PATROL = 7,
    // 8 was RESEARCH. Research happens outside the match; never reuse this id.
    INSTALL = 9,
    REQUISITION = 10,
    // Orders the faction gives from its command post (entity = the post) or an
    // engineer, which used to reach the simulation as direct calls (S12).
    QUEUE_UNIT = 11,                  // extra = unit type, x,y = rally point
    QUEUE_ROAD = 12,                  // entity = engineer, x,y = start, extra = end (two int16, command scale)
    DESTROY_SITE = 13,                // entity = a unit of the side, x,y = the site
    SELECT_REINFORCEMENT_ZONE = 14,   // x,y = the airfield clicked
    REQUEST_REINFORCEMENT = 15,
    // An engineer walks to a site and places what it was told to build there:
    // x,y = the site, extra = what (below 100 a unit type, from 100 a structure),
    // bit 16 = add to the engineer's build queue instead of replacing it.
    ENGINEER_BUILD = 16
};

constexpr uint8_t RETIRED_RESEARCH_COMMAND = 8;
constexpr size_t INPUT_COMMAND_WIRE_SIZE = 20;
struct alignas(4) InputCommand {
    uint32_t tick_id;
    EntityId entity_id;
    uint8_t player_id;
    uint8_t cmd_type;
    int16_t target_x;
    int16_t target_y;
    uint32_t extra;
};

static_assert(sizeof(InputCommand) == 20, "InputCommand should be 20 bytes");

struct ConnectionHandshake {
    uint32_t protocol_version;
    uint32_t client_version;
    uint8_t map_hash[MAP_HASH_LENGTH];
    uint32_t content_version_major;
    uint32_t content_version_minor;
    uint32_t content_version_patch;
    uint8_t visual_pack_id[VISUAL_PACK_ID_LENGTH];
    uint32_t visual_pack_version;
    uint8_t visual_pack_hash[VISUAL_PACK_HASH_LENGTH];
    uint8_t padding[4];
};

inline bool connection_handshake_visual_pack_compatible(
    const ConnectionHandshake& local,
    const ConnectionHandshake& remote) {
    if (local.visual_pack_version != remote.visual_pack_version ||
        std::memcmp(local.visual_pack_id, remote.visual_pack_id, VISUAL_PACK_ID_LENGTH) != 0 ||
        std::memcmp(local.visual_pack_hash, remote.visual_pack_hash, VISUAL_PACK_HASH_LENGTH) != 0) {
        return false;
    }
    bool has_id = false;
    bool has_hash = false;
    for (size_t i = 0; i < VISUAL_PACK_ID_LENGTH; ++i) {
        has_id = has_id || local.visual_pack_id[i] != 0;
    }
    for (size_t i = 0; i < VISUAL_PACK_HASH_LENGTH; ++i) {
        has_hash = has_hash || local.visual_pack_hash[i] != 0;
    }
    return has_id && has_hash;
}

static_assert(sizeof(ConnectionHandshake) == 220, "ConnectionHandshake should be 220 bytes");

} // namespace rts
