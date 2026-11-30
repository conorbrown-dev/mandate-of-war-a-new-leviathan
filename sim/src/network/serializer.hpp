#pragma once

#include <cstddef>
#include <cstdint>

#include "types.hpp"

namespace rts {

size_t serialize_input_command(const InputCommand& cmd, uint8_t* buffer, size_t buffer_size);
size_t deserialize_input_command(const uint8_t* buffer, size_t buffer_size, InputCommand& cmd);

size_t serialize_connection_handshake(const ConnectionHandshake& handshake, uint8_t* buffer, size_t buffer_size);
size_t deserialize_connection_handshake(const uint8_t* buffer, size_t buffer_size, ConnectionHandshake& handshake);

} // namespace rts
