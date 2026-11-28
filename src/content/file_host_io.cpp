#include "content/file_host_io.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

#include "content/definitions.hpp"
#include "content/environment.hpp"
#include "util/host_io.hpp"

namespace rts::content {

namespace {

class FileHostIo final : public HostIo {
public:
    std::optional<std::string> read_text(const std::string& path) override {
        std::ifstream input(path);
        if (!input) return std::nullopt;
        std::stringstream buffer;
        buffer << input.rdbuf();
        return buffer.str();
    }

    bool write_text(const std::string& path, const std::string& text) override {
        std::ofstream output(path, std::ios::trunc);
        if (!output) return false;
        output << text;
        return static_cast<bool>(output);
    }

    std::string data_path(const std::string& filename) override {
        if (const std::string configured_root = read_environment("RTS_DATA_ROOT"); !configured_root.empty()) {
            return (std::filesystem::path(configured_root) / filename).string();
        }
        return (std::filesystem::path("data") / filename).string();
    }

    void log(const std::string& message) override { std::cerr << message; }
};

}  // namespace

void install_file_host_io() {
    static FileHostIo host;
    set_host_io(&host);
    install_content_definitions();
}

}  // namespace rts::content
