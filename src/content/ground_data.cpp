// data/road_network.json and data/off_road.json as the rules' figures.
#include "content/definitions.hpp"

#include <optional>

#include "content/json/json_parser.hpp"
#include "util/host_io.hpp"

namespace rts::content {

namespace {

using data::JsonValue;

// A data file that only changes built-in figures: nothing when it is missing or not a JSON object.
std::optional<JsonValue> optional_object(const char* filename) {
    const auto contents = host_io().read_text(host_io().data_path(filename));
    if (!contents) return std::nullopt;
    auto parsed = data::JsonParser::parse(*contents);
    if (!parsed || parsed->type() != JsonValue::Type::Object) return std::nullopt;
    return parsed;
}

// Whether a field is a figure single precision can hold, which is what these files' readers take.
bool usable(const JsonValue& value) {
    return value.type() == JsonValue::Type::Number && value.as_number().finite_as_single();
}

// A length, rate or factor: the figure as single precision holds it, to 1/65536.
Fixed number(const JsonValue& object, const char* key, Fixed fallback) {
    const auto value = object.get(key);
    return value && usable(*value) ? value->as_number().fixed_through_single() : fallback;
}

}  // namespace

RoadSettings load_road_settings() {
    RoadSettings result;
    const auto parsed = optional_object("road_network.json");
    if (!parsed) return result;
    result.width = mow::sim::max(Fixed::one(), number(*parsed, "width", result.width));
    // The price goes from the decimal straight to Amount.
    if (const auto cost = parsed->get("material_cost"); cost && usable(*cost)) {
        result.material_cost = mow::sim::max(Amount::zero(), cost->as_number().amount());
    }
    result.construction_time_base_seconds = mow::sim::max(Fixed::from_ratio(1, 10), number(*parsed, "construction_time_base_seconds", result.construction_time_base_seconds));
    result.construction_time_per_meter = mow::sim::max(Fixed::zero(), number(*parsed, "construction_time_per_meter", result.construction_time_per_meter));
    result.traversal_cost = mow::sim::clamp(number(*parsed, "traversal_cost", result.traversal_cost), Fixed::from_ratio(1, 4), Fixed::from_int(4));
    return result;
}

OffRoadSettings load_off_road_settings() {
    OffRoadSettings result = default_off_road_settings();
    const auto parsed = optional_object("off_road.json");
    if (!parsed) return result;
    const Fixed zero = Fixed::zero();
    result.wear_per_meter = mow::sim::max(zero, number(*parsed, "wear_per_meter", result.wear_per_meter));
    result.road_wear_multiplier = mow::sim::clamp(number(*parsed, "road_wear_multiplier", result.road_wear_multiplier), zero, Fixed::one());
    result.energy_per_meter = mow::sim::max(zero, number(*parsed, "energy_per_meter", result.energy_per_meter));
    result.material_per_meter = mow::sim::max(zero, number(*parsed, "material_per_meter", result.material_per_meter));
    result.speed_penalty_per_wear = mow::sim::max(zero, number(*parsed, "speed_penalty_per_wear", result.speed_penalty_per_wear));
    result.maximum_speed_penalty = mow::sim::clamp(number(*parsed, "maximum_speed_penalty", result.maximum_speed_penalty), zero, Fixed::from_ratio(9, 10));
    if (const auto factors = parsed->get("unit_factors"); factors && factors->type() == JsonValue::Type::Object) {
        for (const auto& [name, value] : factors->as_object()) {
            const auto type = unit_type_from_key(name);
            if (type && usable(value)) {
                result.unit_factors[*type] = mow::sim::clamp(value.as_number().fixed_through_single(),
                                                             Fixed::from_ratio(1, 10), Fixed::from_int(4));
            }
        }
    }
    return result;
}

}  // namespace rts::content
