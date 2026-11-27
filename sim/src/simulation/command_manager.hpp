#pragma once

#include <vector>

#include "simulation/coord.hpp"
#include "network/types.hpp"
#include "network/buffer.hpp"

namespace rts {

class NetworkPort;

class CommandManager {
public:
    explicit CommandManager(size_t input_buffer_capacity = MAX_COMMANDS_PER_TICK * 2);
    
    void set_network_port(NetworkPort* port);
    
    bool inject_local_command(const InputCommand& cmd);
    bool inject_local_commands(const std::vector<InputCommand>& commands);
    
    bool has_local_commands() const;
    size_t local_command_count() const;
    std::vector<InputCommand> get_local_commands() const;
    
    void flush_local_commands();
    void process_command(uint32_t player_id, uint8_t cmd_type, Coord target_x, Coord target_y, Coord extra_x, Coord extra_y, uint32_t extra);
    
    void clear();
    void clear_local_commands();

private:
    NetworkPort* network_port_{nullptr};
    size_t input_buffer_capacity_;
    std::vector<InputCommand> local_command_queue_;
};

} // namespace rts
