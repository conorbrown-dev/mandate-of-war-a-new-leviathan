#pragma once
// A match as its AI player: each question and order of ai/ai_player.hpp, answered by the match.

#include <memory>

#include "ai/ai_player.hpp"

namespace rts {

class Simulation;

std::unique_ptr<AiPlayer> make_ai_player(Simulation& simulation);

}  // namespace rts
