#pragma once

#include <string>

#include "replay/replay_writer.hpp"

namespace rts {

class Simulation;

// Writes a replay file from outside the simulation. It watches a Simulation
// through its tick observer and, after every tick, appends a portable snapshot
// of the state. The simulation neither owns nor knows about the file.
//
// Construction attaches the observer; destruction detaches it. A Simulation may
// have only one observer, so one recorder per simulation.
class ReplayRecorder {
public:
    explicit ReplayRecorder(Simulation& simulation);
    ~ReplayRecorder();
    ReplayRecorder(const ReplayRecorder&) = delete;
    ReplayRecorder& operator=(const ReplayRecorder&) = delete;

    bool start(const std::string& path) { return writer_.open(path); }
    bool write_header(const ReplayMetadata& metadata) { return writer_.write_header(metadata); }
    bool write_command(const uint8_t* data, size_t size) { return writer_.write_command(data, size); }
    bool write_snapshot(const uint8_t* data, size_t size) { return writer_.write_snapshot(data, size); }
    void close() { writer_.close(); }
    bool is_open() const { return writer_.is_open(); }
    ReplayWriter& writer() { return writer_; }

    // Appends a portable snapshot of the simulation's current state, if the
    // file is open and there is anything to record. Called after every tick.
    void write_portable_snapshot();

private:
    Simulation& simulation_;
    ReplayWriter writer_;
};

}  // namespace rts
