#pragma once

// Saved games on disk: the bytes of save_game.hpp in a file. This is the only place a save
// touches the file system; the simulation itself never does.

#include <string>

namespace rts {
class Simulation;
}

namespace rts::content {

// Both return empty on success, otherwise why not. A save is written to a temporary file next
// to the target and renamed over it, so a crash mid-write never leaves half a save under the
// real name. Loading a file that is refused leaves the simulation as it was.
std::string write_save_file(const std::string& path, const Simulation& simulation);
std::string read_save_file(const std::string& path, Simulation& simulation);

}  // namespace rts::content
