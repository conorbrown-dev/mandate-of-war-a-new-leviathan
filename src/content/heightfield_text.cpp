#include "content/heightfield_text.hpp"

#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>

#include "util/host_io.hpp"

namespace rts {

namespace {
// A width or height: the figure with its fraction cut off. One that does not fit is no size at all.
int size_of(const data::JsonValue& value) {
    const std::int64_t whole = value.as_number().toward_zero();
    return whole > 0 && whole <= std::numeric_limits<int>::max() ? static_cast<int>(whole) : 0;
}
}  // namespace

HeightfieldText read_heightfield_text(const std::string& path) {
    const auto contents = host_io().read_text(path);
    if (!contents) throw std::runtime_error("Heightfield file unavailable: " + path);
    const auto root = data::JsonParser::parse(*contents);
    if (!root) throw std::runtime_error("Heightfield is not valid JSON: " + path);
    const auto format = root->get("format");
    const auto width = root->get("width");
    const auto height = root->get("height");
    auto heights = root->get("heights");
    if (!format || format->as_string() != "heightfield" || !width || !height || !heights ||
        heights->type() != data::JsonValue::Type::Array) {
        throw std::runtime_error("Malformed heightfield: " + path);
    }
    HeightfieldText field;
    field.width = size_of(*width);
    field.height = size_of(*height);
    if (field.width <= 0 || field.height <= 0 ||
        heights->as_array().size() != static_cast<size_t>(field.width) * static_cast<size_t>(field.height)) {
        throw std::runtime_error("Heightfield size mismatch: " + path);
    }
    field.heights = std::move(*heights);
    return field;
}

namespace content {

HeightfieldDefinition load_heightfield_definition(const std::string& path) {
    const HeightfieldText text = read_heightfield_text(path);
    HeightfieldDefinition definition;
    definition.width = text.width;
    definition.height = text.height;
    // The terrain refuses a grid of any other size by its size, before its samples matter.
    if (text.width != Terrain::GRID_SIZE || text.height != Terrain::GRID_SIZE) return definition;
    const auto& samples = text.heights.as_array();
    definition.heights.reserve(samples.size());
    // A sample as the ground has always stored it: through single precision to the nearest 1/65536.
    // Any other route differs in the last places of some heights.
    for (const auto& sample : samples) definition.heights.push_back(sample.as_number().fixed_through_single());
    return definition;
}

}  // namespace content

}  // namespace rts
