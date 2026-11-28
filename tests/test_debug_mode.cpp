#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "bridge/debug_mode.hpp"
#include "test_framework.hpp"

// The bridge's debug methods are off unless a run asks for them (R1).

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

bool asked(std::vector<std::string> engine, std::vector<std::string> user = {}, std::map<std::string, std::string> set = {}) {
    return rts::bridge::debug_bridge_requested(engine, user, [&set](const char* name) {
        const auto found = set.find(name);
        return found == set.end() ? std::string() : found->second;
    });
}
}  // namespace

TEST(the_debug_bridge_is_off_unless_asked_for) {
    check(!asked({}), "a normal start");
    check(!asked({"--path", "godot/project", "--headless"}, {"--other"}), "ordinary arguments");
    check(!asked({}, {}, {{"RTS_AUTO_START_SKIRMISH", "1"}, {"UNIT_COUNT", "5000"}}), "starting a match is not asking");
    check(!asked({}, {}, {{"MANDATE_DEBUG_BRIDGE", "0"}, {"RTS_CONTROL_POINT_SKIRMISH", ""}}), "set to no");
    check(!asked({}, {}, {{"RTS_PROFILE_FRAMES", "0"}}) && !asked({}, {}, {{"RTS_PROFILE_FRAMES", "ten"}}), "no profile");
    check(!asked({"--script", "res://gpu_benchmark.gd"}) && !asked({"--script", "res://main.gd"}), "another script");
    check(!asked({"res://test_units.gd"}) && !asked({"--script"}), "a name that is not run as a script");
}

TEST(each_documented_way_asks_for_the_debug_bridge) {
    for (const char* script : {"res://test.gd", "res://test_skirmish.gd", "res://capture_layout.gd", "res://demo_reel.gd",
                               "res://profile_frames.gd", "res://validation/validation_runner.gd"}) {
        check(asked({"--script", script}), script);
        check(asked({"-s", script}), "the short form");
    }
    check(asked({}, {"--mandate-debug-bridge"}), "the user argument");
    for (const char* name : {"MANDATE_DEBUG_BRIDGE", "RTS_CONTROL_POINT_SKIRMISH", "RTS_REINFORCEMENT_DELIVERY_SMOKE"}) {
        check(asked({}, {}, {{name, "1"}}), name);
    }
    check(asked({}, {}, {{"MANDATE_VALIDATION_SCENARIO", "road_construction"}}), "a gameplay validation run");
    check(asked({}, {}, {{"RTS_PROFILE_FRAMES", "120"}}), "the scale profile");
}
