#include "simulation/playback_system.hpp"

#include <vector>


namespace rts::playback {

void playback_system(PlaybackScript& playback, CommandManager& commands, uint32_t tick) {
    std::vector<InputCommand> due;
    while (playback.cursor < playback.orders.size() && playback.orders[playback.cursor].tick_id <= tick) {
        if (playback.orders[playback.cursor].tick_id == tick) due.push_back(playback.orders[playback.cursor]);
        ++playback.cursor;
    }
    if (!due.empty()) commands.inject_local_commands(due);
}

}  // namespace rts::playback
