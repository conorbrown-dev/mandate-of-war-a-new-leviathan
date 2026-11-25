#include "content/save_file.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>
#include <vector>

#include "simulation/save_game.hpp"
#include "simulation/simulation.hpp"

namespace rts::content {

std::string write_save_file(const std::string& path, const Simulation& simulation) {
    const std::vector<uint8_t> bytes = save_to_bytes(simulation);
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
        return "could not move the save into place at " + path;
    }
    return {};
}

std::string read_save_file(const std::string& path, Simulation& simulation) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return "cannot open " + path;
    const std::vector<char> raw((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::vector<uint8_t> bytes(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) bytes[i] = static_cast<uint8_t>(raw[i]);
    return load_from_bytes(simulation, bytes);
}

}  // namespace rts::content
