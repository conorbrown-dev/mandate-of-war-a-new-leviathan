#pragma once

// Reading a saved match record back (the simulation writes it: simulation/match_record.hpp).

#include <string>
#include <vector>

#include "network/types.hpp"

namespace rts::content {

// The orders of a saved record, ready for playback. Returns false and leaves the output empty when
// the record is unreadable.
bool commands_from_match_record(const std::string& json, std::vector<InputCommand>& commands);

}  // namespace rts::content
