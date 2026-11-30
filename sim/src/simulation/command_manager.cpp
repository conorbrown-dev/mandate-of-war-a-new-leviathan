#include "simulation/number_types.hpp"
#include "simulation/command_manager.hpp"
#include "network/types.hpp"

namespace rts {

CommandManager::CommandManager(size_t input_buffer_capacity)
    : input_buffer_capacity_(input_buffer_capacity) {
}

bool CommandManager::inject_local_command(const InputCommand& cmd) {
    if (local_command_queue_.size() >= input_buffer_capacity_) {
        return false;
    }
    local_command_queue_.push_back(cmd);
    return true;
}

bool CommandManager::inject_local_commands(const std::vector<InputCommand>& commands) {
    if (commands.size() > input_buffer_capacity_ - local_command_queue_.size()) {
        return false;
    }
    local_command_queue_.insert(local_command_queue_.end(), commands.begin(), commands.end());
    return true;
}

bool CommandManager::has_local_commands() const {
    return !local_command_queue_.empty();
}

size_t CommandManager::local_command_count() const {
    return local_command_queue_.size();
}

std::vector<InputCommand> CommandManager::get_local_commands() const {
    return local_command_queue_;
}

void CommandManager::clear() {
    local_command_queue_.clear();
}

void CommandManager::clear_local_commands() {
    local_command_queue_.clear();
}

} // namespace rts
