#pragma once

namespace rts::content {

// Installs the file-backed HostIo (src/util/host_io.hpp): data files are read
// from $RTS_DATA_ROOT or ./data, and diagnostics go to stderr. Every program that
// runs the simulation calls this once, before the first Simulation is created:
// tests, tools and the Godot bridge. Safe to call more than once.
void install_file_host_io();

}  // namespace rts::content
