#include "map/heightfield_file.hpp"

#include <sstream>
#include <stdexcept>

#include "content/heightfield_text.hpp"
#include "util/host_io.hpp"

namespace rts {

Heightfield read_heightfield(const std::string& path) {
    const HeightfieldText text = read_heightfield_text(path);
    Heightfield field;
    field.width = text.width;
    field.height = text.height;
    const auto& samples = text.heights.as_array();
    field.heights.reserve(samples.size());
    for (const auto& sample : samples) field.heights.push_back(static_cast<float>(sample.as_number().to_double()));
    return field;
}

void write_heightfield(const std::string& path, int width, int height, const std::vector<float>& heights) {
    std::ostringstream output;
    output << "{\"format\":\"heightfield\",\"version\":1,\"width\":" << width
           << ",\"height\":" << height << ",\"heights\":[";
    output.precision(9);
    for (size_t index = 0; index < heights.size(); ++index) {
        if (index > 0) output << ',';
        output << heights[index];
    }
    output << "]}\n";
    if (!host_io().write_text(path, output.str())) throw std::runtime_error("Heightfield write failed: " + path);
}

}  // namespace rts
