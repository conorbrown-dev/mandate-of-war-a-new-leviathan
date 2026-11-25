#include "replay/replay_recorder.hpp"

#include <iostream>
#include <vector>

#include "network/portable_snapshot.hpp"
#include "simulation/simulation.hpp"

namespace rts {

ReplayRecorder::ReplayRecorder(Simulation& simulation) : simulation_(simulation) {
    simulation_.set_tick_observer([this](Simulation&) { write_portable_snapshot(); });
}

ReplayRecorder::~ReplayRecorder() {
    simulation_.set_tick_observer(nullptr);
}

void ReplayRecorder::write_portable_snapshot() {
    if (!writer_.is_open()) return;
    auto state = simulation_.get_state();
    if (state.entity_ids.empty()) return;

    std::vector<uint8_t> buffer(4000032);
    size_t encoded_size = 0;
    const SnapshotError error = encode_portable_snapshot(
        state.entity_ids.data(),
        state.positions_x.data(),
        state.positions_y.data(),
        nullptr,
        state.velocities_x.data(),
        state.velocities_y.data(),
        nullptr,
        state.health_current.data(),
        state.health_max.data(),
        state.is_dead.data(),
        static_cast<uint32_t>(state.entity_ids.size()),
        simulation_.simulation_tick(),
        buffer.data(),
        buffer.size(),
        &encoded_size);

    if (error == SnapshotError::OK) {
        std::cerr << "write_replay_portable_snapshot: encoded_size = " << encoded_size << "\n";
        writer_.write_snapshot(buffer.data(), encoded_size);
    } else {
        std::cerr << "write_replay_portable_snapshot: encode failed with error " << static_cast<int>(error) << "\n";
    }
}

}  // namespace rts
