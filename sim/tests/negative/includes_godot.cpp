// Negative compile test: this file MUST NOT compile against mow_sim's include
// paths. Do not "fix" it. See sim/CMakeLists.txt (sim_cannot_include_godot).
#include <godot_cpp/godot.hpp>

#include "mow/sim/fixed.hpp"

int mow_sim_negative_godot_value() { return 0; }
