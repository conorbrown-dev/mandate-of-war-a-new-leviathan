#include "util/host_io.hpp"

#include <cstdarg>
#include <cstdio>

namespace rts {

namespace {

class EmptyHost final : public HostIo {
public:
    std::optional<std::string> read_text(const std::string&) override { return std::nullopt; }
    bool write_text(const std::string&, const std::string&) override { return false; }
    std::string data_path(const std::string& filename) override { return "data/" + filename; }
    void log(const std::string&) override {}
};

EmptyHost& empty_host() {
    static EmptyHost host;
    return host;
}

HostIo* installed_host = nullptr;

}  // namespace

void set_host_io(HostIo* host) { installed_host = host; }

HostIo& host_io() { return installed_host ? *installed_host : empty_host(); }

void log_message(const char* format, ...) {
    char buffer[1024];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    host_io().log(buffer);
}

}  // namespace rts
