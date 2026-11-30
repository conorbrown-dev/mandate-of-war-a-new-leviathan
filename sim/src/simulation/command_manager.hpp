#pragma once

#include <vector>

#include "simulation/number_types.hpp"
#include "network/types.hpp"

namespace rts {

class CommandManager {
public:
    explicit CommandManager(size_t input_buffer_capacity = MAX_COMMANDS_PER_TICK * 2);
    
    bool inject_local_command(const InputCommand& cmd);
    bool inject_local_commands(const std::vector<InputCommand>& commands);
    
    // The most commands that may wait for the next tick.
    size_t capacity() const { return input_buffer_capacity_; }
    bool has_local_commands() const;
    size_t local_command_count() const;
    std::vector<InputCommand> get_local_commands() const;
    
    void clear();
    void clear_local_commands();

private:
    size_t input_buffer_capacity_;
    std::vector<InputCommand> local_command_queue_;
};

} // namespace rts
