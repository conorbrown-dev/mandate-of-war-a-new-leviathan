#include "network/serializer.hpp"
#include <cstddef>
#include <cstring>

namespace rts {

namespace {

void write_u16_le(uint8_t* destination, uint16_t value) {
    destination[0] = static_cast<uint8_t>(value & 0xFFU);
    destination[1] = static_cast<uint8_t>((value >> 8U) & 0xFFU);
}

void write_u32_le(uint8_t* destination, uint32_t value) {
    destination[0] = static_cast<uint8_t>(value & 0xFFU);
    destination[1] = static_cast<uint8_t>((value >> 8U) & 0xFFU);
    destination[2] = static_cast<uint8_t>((value >> 16U) & 0xFFU);
    destination[3] = static_cast<uint8_t>((value >> 24U) & 0xFFU);
}

uint16_t read_u16_le(const uint8_t* source) {
    return static_cast<uint16_t>(source[0]) |
           static_cast<uint16_t>(static_cast<uint16_t>(source[1]) << 8U);
}

uint32_t read_u32_le(const uint8_t* source) {
    return static_cast<uint32_t>(source[0]) |
           (static_cast<uint32_t>(source[1]) << 8U) |
           (static_cast<uint32_t>(source[2]) << 16U) |
           (static_cast<uint32_t>(source[3]) << 24U);
}

} // namespace

size_t serialize_input_command(const InputCommand& cmd, uint8_t* buffer, size_t buffer_size) {
    if (!buffer || buffer_size < INPUT_COMMAND_WIRE_SIZE) {
        return 0;
    }

    std::memset(buffer, 0, INPUT_COMMAND_WIRE_SIZE);
    write_u32_le(buffer, cmd.tick_id);
    write_u32_le(buffer + 4, cmd.entity_id);
    buffer[8] = cmd.player_id;
    buffer[9] = cmd.cmd_type;
    write_u16_le(buffer + 10, static_cast<uint16_t>(cmd.target_x));
    write_u16_le(buffer + 12, static_cast<uint16_t>(cmd.target_y));
    write_u32_le(buffer + 14, cmd.extra);
    return INPUT_COMMAND_WIRE_SIZE;
}

size_t deserialize_input_command(const uint8_t* buffer, size_t buffer_size, InputCommand& cmd) {
    if (!buffer || buffer_size < INPUT_COMMAND_WIRE_SIZE) {
        return 0;
    }

    cmd.tick_id = read_u32_le(buffer);
    cmd.entity_id = read_u32_le(buffer + 4);
    cmd.player_id = buffer[8];
    cmd.cmd_type = buffer[9];
    cmd.target_x = static_cast<int16_t>(read_u16_le(buffer + 10));
    cmd.target_y = static_cast<int16_t>(read_u16_le(buffer + 12));
    cmd.extra = read_u32_le(buffer + 14);
    return INPUT_COMMAND_WIRE_SIZE;
}

size_t serialize_connection_handshake(const ConnectionHandshake& handshake, uint8_t* buffer, size_t buffer_size) {
    if (!buffer || buffer_size < sizeof(ConnectionHandshake)) {
        return 0;
    }

	std::memset(buffer, 0, sizeof(ConnectionHandshake));
	uint8_t* ptr = buffer;
    write_u32_le(ptr, handshake.protocol_version);
    ptr += sizeof(uint32_t);
    
    write_u32_le(ptr, handshake.client_version);
    ptr += sizeof(uint32_t);
    
    std::memcpy(ptr, handshake.map_hash, MAP_HASH_LENGTH);
    ptr += MAP_HASH_LENGTH;
    
    write_u32_le(ptr, handshake.content_version_major);
    ptr += sizeof(uint32_t);
    
    write_u32_le(ptr, handshake.content_version_minor);
    ptr += sizeof(uint32_t);
    
	write_u32_le(ptr, handshake.content_version_patch);
	ptr += sizeof(uint32_t);


	std::memcpy(ptr, handshake.visual_pack_id, VISUAL_PACK_ID_LENGTH);
	ptr += VISUAL_PACK_ID_LENGTH;
	write_u32_le(ptr, handshake.visual_pack_version);
	ptr += sizeof(uint32_t);
	std::memcpy(ptr, handshake.visual_pack_hash, VISUAL_PACK_HASH_LENGTH);
	ptr += VISUAL_PACK_HASH_LENGTH;
	std::memcpy(ptr, handshake.padding, 4);
    
    return sizeof(ConnectionHandshake);
}

size_t deserialize_connection_handshake(const uint8_t* buffer, size_t buffer_size, ConnectionHandshake& handshake) {
    if (!buffer || buffer_size < sizeof(ConnectionHandshake)) {
        return 0;
    }

    const uint8_t* ptr = buffer;
    handshake.protocol_version = read_u32_le(ptr);
    ptr += sizeof(uint32_t);
    
    handshake.client_version = read_u32_le(ptr);
    ptr += sizeof(uint32_t);
    
    std::memcpy(handshake.map_hash, ptr, MAP_HASH_LENGTH);
    ptr += MAP_HASH_LENGTH;
    
    handshake.content_version_major = read_u32_le(ptr);
    ptr += sizeof(uint32_t);
    
    handshake.content_version_minor = read_u32_le(ptr);
    ptr += sizeof(uint32_t);
    
	handshake.content_version_patch = read_u32_le(ptr);
	ptr += sizeof(uint32_t);


	std::memcpy(handshake.visual_pack_id, ptr, VISUAL_PACK_ID_LENGTH);
	ptr += VISUAL_PACK_ID_LENGTH;
	handshake.visual_pack_version = read_u32_le(ptr);
	ptr += sizeof(uint32_t);
	std::memcpy(handshake.visual_pack_hash, ptr, VISUAL_PACK_HASH_LENGTH);
	ptr += VISUAL_PACK_HASH_LENGTH;
	std::memcpy(handshake.padding, ptr, 4);
    
    return sizeof(ConnectionHandshake);
}

} // namespace rts
