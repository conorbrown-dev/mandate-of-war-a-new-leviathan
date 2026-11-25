#pragma once

#include <optional>
#include <string>

namespace rts {

// Everything the rules code may ask of the outside world: read a data file,
// write one, find the data directory, and report a diagnostic. It replaces
// direct file, environment and console access inside the simulation (migration
// step S7). The content layer (src/content/) implements it; tests, tools and the
// bridge install it once at start-up with set_host_io().
//
// With nothing installed the simulation sees an empty world: reads return
// nothing (so callers raise their usual "required data is missing" errors),
// writes fail, and diagnostics are dropped.
class HostIo {
public:
    virtual ~HostIo() = default;
    virtual std::optional<std::string> read_text(const std::string& path) = 0;
    virtual bool write_text(const std::string& path, const std::string& text) = 0;
    // Where a game data file (unit stats, tables) lives; honours RTS_DATA_ROOT.
    virtual std::string data_path(const std::string& filename) = 0;
    virtual void log(const std::string& message) = 0;
};

// Not owned. nullptr restores the built-in empty host.
void set_host_io(HostIo* host);
HostIo& host_io();

// printf-style diagnostic, delivered to the installed host's log().
void log_message(const char* format, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

}  // namespace rts
