#pragma once

// Heightfield files in single precision, for the map editor's loader and for tools and tests that
// make ground. The simulation does not use this: it stores its own heights (simulation/terrain.hpp).

#include <string>
#include <vector>

namespace rts {

struct Heightfield {
    int width = 0;
    int height = 0;
    std::vector<float> heights;
};

// Both go through the simulation's file host, and throw std::runtime_error on failure.
Heightfield read_heightfield(const std::string& path);
void write_heightfield(const std::string& path, int width, int height, const std::vector<float>& heights);

}  // namespace rts
