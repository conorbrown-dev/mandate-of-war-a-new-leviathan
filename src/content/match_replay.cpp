#include "content/match_replay.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>
#include <vector>

#include "content/scenario_loader.hpp"
#include "simulation/world_setup.hpp"
#include "util/host_io.hpp"

namespace rts::content {

std::string load_match_scenario(const ReplaySetup& setup, ScenarioDefinition& definition) {
    if (setup.scenario_id.empty() || setup.map_size_km == 0) return "a replay setup needs a scenario and a map size";
    if (!is_scenario_id(setup.scenario_id)) return "'" + setup.scenario_id + "' is not the name of a scenario";
    if (setup.map_size_km > kLargestTheaterKm) {
        return "a map is at most " + std::to_string(kLargestTheaterKm) + " km wide, not " + std::to_string(setup.map_size_km);
    }
    const std::string path = host_io().data_path("scenarios/" + setup.scenario_id + "/scenario.json");
    std::string problem = load_scenario(path, definition, static_cast<double>(setup.map_size_km) / 40.0);
    if (!problem.empty()) return problem;
    if (setup.has_seed) definition.layout.seed = setup.seed;
    if (!setup.ai_doctrine.empty()) definition.sides[1].ai_doctrine = setup.ai_doctrine;
    if (!setup.ai_difficulty.empty()) definition.sides[1].ai_difficulty = setup.ai_difficulty;
    return {};
}

std::string start_world(Simulation& simulation, const ReplaySetup& setup) {
    ScenarioDefinition definition;
    if (std::string problem = load_match_scenario(setup, definition); !problem.empty()) return problem;
    WorldBuildOptions options;
    options.ai_assault = setup.ai_assault;
    return WorldSetup(simulation).build(definition, options);
}

void ReplayRecording::tick_done(const Simulation& simulation) {
    const uint32_t tick = simulation.simulation_tick();
    if (tick != 0 && tick % kReplayCheckpointTicks == 0) checkpoints_.push_back({tick, simulation.full_state_hash()});
}

Replay ReplayRecording::finish(const Simulation& simulation) const {
    Replay replay;
    replay.setup = setup_;
    const bool ai_plays = simulation.ai_enabled() && simulation.world_summary().built;
    const int ai_faction = simulation.world_summary().faction[1];
    for (const InputCommand& command : simulation.command_log()) {
        if (ai_plays && command.player_id == ai_faction) continue;
        replay.commands.push_back(command);
    }
    replay.end_tick = simulation.simulation_tick();
    replay.end_hash = simulation.full_state_hash();
    replay.checkpoints = checkpoints_;
    // A checkpoint at the very last tick is the end hash; keep the list to ticks before it.
    while (!replay.checkpoints.empty() && replay.checkpoints.back().tick >= replay.end_tick) replay.checkpoints.pop_back();
    return replay;
}

ReplayVerdict play_replay(const Replay& replay, Simulation& simulation) {
    ReplayVerdict verdict;
    const std::string problem = start_world(simulation, replay.setup);
    if (!problem.empty()) {
        verdict.message = "the replay's world could not be built: " + problem;
        return verdict;
    }
    WorldSetup(simulation).play_recording(replay.commands);
    size_t next_checkpoint = 0;
    while (simulation.simulation_tick() < replay.end_tick) {
        simulation.step();
        const uint32_t tick = simulation.simulation_tick();
        if (next_checkpoint < replay.checkpoints.size() && replay.checkpoints[next_checkpoint].tick == tick) {
            if (simulation.full_state_hash() != replay.checkpoints[next_checkpoint].hash) {
                verdict.first_bad_tick = tick;
                verdict.message = "desync: the simulation no longer matches the replay at tick " + std::to_string(tick);
                return verdict;
            }
            ++next_checkpoint;
        }
    }
    if (simulation.full_state_hash() != replay.end_hash) {
        verdict.first_bad_tick = replay.end_tick;
        verdict.message = "desync: the simulation does not end where the replay did (tick " + std::to_string(replay.end_tick) + ")";
        return verdict;
    }
    verdict.matched = true;
    verdict.message = "the replay played back to the same state at tick " + std::to_string(replay.end_tick);
    return verdict;
}

std::string write_replay_file(const std::string& path, const Replay& replay) {
    const std::vector<uint8_t> bytes = replay_to_bytes(replay);
    const std::string partial = path + ".partial";
    {
        std::ofstream file(partial, std::ios::binary | std::ios::trunc);
        if (!file) return "cannot create " + partial;
        file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        file.flush();
        if (!file) return "could not write " + partial;
    }
    std::error_code problem;
    std::filesystem::rename(partial, path, problem);
    if (problem) {
        std::filesystem::remove(partial, problem);
        return "could not move the replay into place at " + path;
    }
    return {};
}

std::string read_replay_file(const std::string& path, Replay& replay) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return "cannot open " + path;
    const std::vector<char> raw((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::vector<uint8_t> bytes(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) bytes[i] = static_cast<uint8_t>(raw[i]);
    return replay_from_bytes(bytes, replay);
}

}  // namespace rts::content
