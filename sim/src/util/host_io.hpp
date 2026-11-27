#pragma once

#include <optional>
#include <string>
#include <type_traits>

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

// What printf can name: numbers, enums and pointers (an array passes as a pointer). Not Fixed, Amount
// or any other class: a C variadic function takes their bytes and prints garbage.
template <class T>
inline constexpr bool log_printable =
    std::is_arithmetic_v<std::decay_t<T>> || std::is_enum_v<std::decay_t<T>> ||
    std::is_pointer_v<std::decay_t<T>> || std::is_null_pointer_v<std::decay_t<T>>;

// printf-style diagnostic, delivered to the installed host's log(). This is the function a call with
// printable arguments gets (so the compiler can still check them against the format, where it does).
void log_message(const char* format, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

// A call with any other argument gets this instead, an exact match where the function above would
// take anything, and does not compile. Convert the value first (a Fixed or Amount to a number).
template <class... Args>
    requires(!(log_printable<Args> && ...))
void log_message(const char*, const Args&...) {
    static_assert((log_printable<Args> && ...),
                  "log_message cannot print this argument: pass a number, an enum or a pointer");
}

}  // namespace rts
