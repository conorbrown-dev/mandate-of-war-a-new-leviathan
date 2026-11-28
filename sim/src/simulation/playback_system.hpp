#pragma once
// System "feed_playback". Orders that ran at this tick go back into the queue in their original
// order, so formations regroup exactly as they did.
#include <cstdint>

#include "simulation/command_manager.hpp"
#include "simulation/world_state.hpp"

namespace rts::playback {

void playback_system(PlaybackScript& playback, CommandManager& commands, uint32_t tick);

}  // namespace rts::playback
