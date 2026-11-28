#pragma once

// Starting a world from a setup, recording a match, and playing a replay back. Content, because
// all three read the scenario files; the simulation itself never does.

#include <string>

#include "simulation/replay_file.hpp"
#include "simulation/scenario_definition.hpp"

namespace rts {
class Simulation;
}

namespace rts::content {

// The scenario a setup describes, from the data directory, with the map size and the setup's
// overrides applied: what start_world builds, and what content_hash.hpp hashes for the match.
// Empty on success, otherwise why not.
std::string load_match_scenario(const ReplaySetup& setup, ScenarioDefinition& out);

// Builds the world a setup describes into `simulation` (loading its scenario from the data
// directory). This is the one way a match is started from data: the game, the headless runner and
// replays all use it. Empty on success, otherwise why not.
std::string start_world(Simulation& simulation, const ReplaySetup& setup);

// Watches a match so it can become a replay. Call tick_done() after every Simulation::step().
class ReplayRecording {
public:
    explicit ReplayRecording(ReplaySetup setup) : setup_(std::move(setup)) {}
    void tick_done(const Simulation& simulation);
    // The replay of everything so far. Orders from the AI side are left out (it plays them again
    // itself); everything else the simulation was given is kept.
    Replay finish(const Simulation& simulation) const;

private:
    ReplaySetup setup_;
    std::vector<ReplayCheckpoint> checkpoints_;
};

struct ReplayVerdict {
    bool matched = false;
    uint32_t first_bad_tick = 0;   // when not matched: the tick of the first hash that differed
    std::string message;           // why, in words
};

// Builds the setup's world, feeds the orders and runs to the last tick, comparing the hash at every
// checkpoint and at the end. `simulation` is left at the end of the run.
ReplayVerdict play_replay(const Replay& replay, Simulation& simulation);

// Replays on disk, written whole (to <path>.partial, then renamed) and read back with the checks of
// replay_from_bytes. Empty on success, otherwise why not.
std::string write_replay_file(const std::string& path, const Replay& replay);
std::string read_replay_file(const std::string& path, Replay& replay);

}  // namespace rts::content
