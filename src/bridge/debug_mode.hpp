#pragma once

// The bridge's DEBUG methods (gdextension/bridge_methods.txt) change a world directly, outside the
// command queue, so a normal game must not have them. This says whether a run asked for them. The
// extension asks once, as it starts, and the answer never changes. Without one of these it is no:
//
//   - the environment variable MANDATE_DEBUG_BRIDGE=1;
//   - the user argument --mandate-debug-bridge (after "--" on Godot's command line);
//   - a developer script run with --script: test.gd, test_*, capture_*, demo_*, profile_*, or one
//     in a validation/ folder (the same names tools/check_bridge_methods.py lets call them);
//   - a gameplay validation run, which sets MANDATE_VALIDATION_SCENARIO (tools/validate.py);
//   - main.gd's own developer start modes: RTS_CONTROL_POINT_SKIRMISH=1,
//     RTS_REINFORCEMENT_DELIVERY_SMOKE=1, or RTS_PROFILE_FRAMES set to a number above zero.

#include <algorithm>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace rts::bridge {

inline bool is_developer_script(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    const std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
    if (name == "test.gd") return true;
    for (const std::string_view prefix : {"test_", "capture_", "demo_", "profile_"}) {
        if (name.starts_with(prefix)) return true;
    }
    return path.find("/validation/") != std::string_view::npos || path.starts_with("validation/");
}

// `environment` answers "" for a variable that is not set.
inline bool debug_bridge_requested(const std::vector<std::string>& engine_arguments,
                                   const std::vector<std::string>& user_arguments,
                                   const std::function<std::string(const char*)>& environment) {
    for (const char* name : {"MANDATE_DEBUG_BRIDGE", "RTS_CONTROL_POINT_SKIRMISH", "RTS_REINFORCEMENT_DELIVERY_SMOKE"}) {
        if (environment(name) == "1") return true;
    }
    if (!environment("MANDATE_VALIDATION_SCENARIO").empty()) return true;
    const std::string frames = environment("RTS_PROFILE_FRAMES");
    if (!frames.empty() && std::all_of(frames.begin(), frames.end(), [](char c) { return c >= '0' && c <= '9'; }) &&
        frames.find_first_not_of('0') != std::string::npos) return true;
    if (std::find(user_arguments.begin(), user_arguments.end(), "--mandate-debug-bridge") != user_arguments.end()) return true;
    for (std::size_t index = 0; index + 1 < engine_arguments.size(); ++index) {
        if ((engine_arguments[index] == "--script" || engine_arguments[index] == "-s") &&
            is_developer_script(engine_arguments[index + 1])) return true;
    }
    return false;
}

}  // namespace rts::bridge
