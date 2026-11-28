#pragma once

// A heightfield file, read and checked, with its samples as the parser gave them. The terrain turns
// them into the heights it stores, and the map editor's loader (src/map) into its own numbers.
//
// A heightfield file is JSON: {"format":"heightfield","version":1,"width":W,"height":H,
// "heights":[...]}, in row order with heights in meters.

#include <string>

#include "data/json_parser.hpp"

namespace rts {

struct HeightfieldText {
    int width = 0;
    int height = 0;
    data::JsonValue heights;   // an array of width * height samples
};

// Throws std::runtime_error when the file is missing or is not a whole heightfield.
HeightfieldText read_heightfield_text(const std::string& path);

}  // namespace rts
