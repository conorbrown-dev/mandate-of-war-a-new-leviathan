#include "test_framework.hpp"
#include "network/types.hpp"
#include "network/serializer.hpp"
#include "simulation/command_manager.hpp"

#include <cstring>
#include <stdexcept>

TEST(input_command_serialization) {
    using namespace rts;
    
    InputCommand cmd{};
    cmd.tick_id = 12345;
    cmd.entity_id = 42;
    cmd.player_id = 1;
    cmd.cmd_type = static_cast<uint8_t>(CommandType::MOVE);
    cmd.target_x = -10525;
    cmd.target_y = 4750;
    cmd.extra = 0x12345678U;
    
    uint8_t buffer[64];
    size_t serialized = serialize_input_command(cmd, buffer, sizeof(buffer));
    
    if (serialized != sizeof(InputCommand)) {
        throw std::runtime_error("Serialization should produce exactly sizeof(InputCommand) bytes");
    }
    
    InputCommand decoded;
    size_t deserialized = deserialize_input_command(buffer, sizeof(buffer), decoded);
    
    if (deserialized != sizeof(InputCommand)) {
        throw std::runtime_error("Deserialization should read exactly sizeof(InputCommand) bytes");
    }
    
    if (decoded.tick_id != cmd.tick_id) {
        throw std::runtime_error("Decoded tick_id should match original");
    }
    if (decoded.player_id != cmd.player_id) {
        throw std::runtime_error("Decoded player_id should match original");
    }
    if (decoded.entity_id != cmd.entity_id) {
        throw std::runtime_error("Decoded entity_id should match original");
    }
    if (decoded.cmd_type != cmd.cmd_type) {
        throw std::runtime_error("Decoded cmd_type should match original");
    }
    if (decoded.target_x != cmd.target_x) {
        throw std::runtime_error("Decoded target_x should match original");
    }
    if (decoded.target_y != cmd.target_y) {
        throw std::runtime_error("Decoded target_y should match original");
    }
    if (decoded.extra != cmd.extra) {
        throw std::runtime_error("Decoded extra should match original");
    }
    if (buffer[18] != 0 || buffer[19] != 0) {
        throw std::runtime_error("Reserved wire bytes must be deterministically initialized");
    }
}

TEST(connection_handshake_visual_pack_round_trip) {
    using namespace rts;

    ConnectionHandshake handshake{};
    handshake.protocol_version = NETWORK_PROTOCOL_VERSION;
    handshake.client_version = 7;
    handshake.content_version_major = 1;
    handshake.content_version_minor = 2;
    handshake.content_version_patch = 3;
    handshake.visual_pack_version = 4;
    std::memcpy(handshake.visual_pack_id, "mandate_of_war.prototype_visuals", 32);
    for (size_t i = 0; i < VISUAL_PACK_HASH_LENGTH; ++i) {
        handshake.visual_pack_hash[i] = static_cast<uint8_t>(i);
    }

    uint8_t buffer[sizeof(ConnectionHandshake)]{};
    if (serialize_connection_handshake(handshake, buffer, sizeof(buffer)) != sizeof(ConnectionHandshake)) {
        throw std::runtime_error("Visual-pack handshake should serialize at its fixed wire size");
    }
    ConnectionHandshake decoded{};
    if (deserialize_connection_handshake(buffer, sizeof(buffer), decoded) != sizeof(ConnectionHandshake) ||
        decoded.visual_pack_version != handshake.visual_pack_version ||
        std::memcmp(decoded.visual_pack_id, handshake.visual_pack_id, VISUAL_PACK_ID_LENGTH) != 0 ||
        std::memcmp(decoded.visual_pack_hash, handshake.visual_pack_hash, VISUAL_PACK_HASH_LENGTH) != 0) {
        throw std::runtime_error("Visual-pack handshake fields must round-trip exactly");
    }
}

TEST(connection_handshake_visual_pack_compatibility_rejects_mismatch) {
    using namespace rts;

    ConnectionHandshake local{};
    ConnectionHandshake remote{};
    local.visual_pack_version = remote.visual_pack_version = 1;
    std::memcpy(local.visual_pack_id, "pack", 4);
    std::memcpy(remote.visual_pack_id, "pack", 4);
    std::memset(local.visual_pack_hash, 0xAB, VISUAL_PACK_HASH_LENGTH);
    std::memcpy(remote.visual_pack_hash, local.visual_pack_hash, VISUAL_PACK_HASH_LENGTH);
    if (!connection_handshake_visual_pack_compatible(local, remote)) {
        throw std::runtime_error("Matching visual-pack identities should be accepted");
    }
    remote.visual_pack_version++;
    if (connection_handshake_visual_pack_compatible(local, remote)) {
        throw std::runtime_error("Mismatched visual-pack versions must be rejected");
    }
    remote.visual_pack_version = local.visual_pack_version;
    remote.visual_pack_hash[0]++;
    if (connection_handshake_visual_pack_compatible(local, remote)) {
        throw std::runtime_error("Mismatched visual-pack hashes must be rejected");
    }
    std::memset(remote.visual_pack_hash, 0, VISUAL_PACK_HASH_LENGTH);
    if (connection_handshake_visual_pack_compatible(local, remote)) {
        throw std::runtime_error("Empty visual-pack hashes must be rejected");
    }
}

TEST(command_manager_capacity_is_fail_closed) {
    using namespace rts;

    CommandManager manager(1);
    InputCommand first{};
    InputCommand second{};
    if (!manager.inject_local_command(first) || manager.inject_local_command(second) ||
        manager.local_command_count() != 1) {
        throw std::runtime_error("Command queue must reject overflow without partial mutation");
    }
}
