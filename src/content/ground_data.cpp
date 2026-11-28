// data/road_network.json and data/off_road.json as the rules' figures. Every figure is required,
// of its kind and inside its limits: the simulation has none of its own to fall back on.
#include "content/definitions.hpp"

#include <stdexcept>
#include <string>

#include "content/json/json_parser.hpp"

namespace rts::content {

namespace {

using data::JsonValue;

class GroundFile {
public:
    explicit GroundFile(const char* name) : name_(name) {
        auto parsed = data::JsonParser::parse(read_game_data(name));
        if (!parsed || parsed->type() != JsonValue::Type::Object) refuse("not a JSON object");
        root_ = *parsed;
    }

    [[noreturn]] void refuse(const std::string& what) const { throw std::runtime_error(std::string(name_) + ": " + what); }

    JsonValue field(const char* key, JsonValue::Type type, const char* kind) const {
        const auto value = root_.get(key);
        if (!value) refuse(std::string(key) + " is missing");
        if (value->type() != type) refuse(std::string(key) + " must be " + kind);
        return *value;
    }
    // A length, rate or factor: the figure as single precision holds it, to 1/65536.
    Fixed geometry(const JsonValue& value, const std::string& what, Fixed low, Fixed high) const {
        if (value.type() != JsonValue::Type::Number) refuse(what + " must be a number");
        if (!value.as_number().finite_as_single()) refuse(what + " is out of range");
        const Fixed figure = value.as_number().fixed_through_single();
        if (figure < low || figure > high) refuse(what + " is out of range");
        return figure;
    }
    Fixed number(const char* key, Fixed low, Fixed high) const {
        return geometry(field(key, JsonValue::Type::Number, "a number"), key, low, high);
    }
    // A price: the decimal figure, straight to whole millionths.
    Amount price(const char* key, Amount high) const {
        const Amount figure = field(key, JsonValue::Type::Number, "a number").as_number().amount();
        if (figure < Amount::zero() || figure > high) refuse(std::string(key) + " is out of range");
        return figure;
    }

private:
    const char* name_;
    JsonValue root_;
};

}  // namespace

RoadSettings load_road_settings() {
    const GroundFile file("road_network.json");
    RoadSettings result;
    result.width = file.number("width", Fixed::one(), Fixed::from_int(1000));
    result.material_cost = file.price("material_cost", Amount::from_int(1000000000));
    result.construction_time_base_seconds = file.number("construction_time_base_seconds", Fixed::from_ratio(1, 10), Fixed::from_int(86400));
    result.construction_time_per_meter = file.number("construction_time_per_meter", Fixed::zero(), Fixed::from_int(1000));
    result.traversal_cost = file.number("traversal_cost", Fixed::from_ratio(1, 4), Fixed::from_int(4));
    return result;
}

OffRoadSettings load_off_road_settings() {
    const GroundFile file("off_road.json");
    const Fixed zero = Fixed::zero(), most = Fixed::from_int(1000);
    OffRoadSettings result;
    result.wear_per_meter = file.number("wear_per_meter", zero, most);
    result.road_wear_multiplier = file.number("road_wear_multiplier", zero, Fixed::one());
    result.energy_per_meter = file.number("energy_per_meter", zero, most);
    result.material_per_meter = file.number("material_per_meter", zero, most);
    result.speed_penalty_per_wear = file.number("speed_penalty_per_wear", zero, most);
    result.maximum_speed_penalty = file.number("maximum_speed_penalty", zero, Fixed::from_ratio(9, 10));
    const JsonValue factors = file.field("unit_factors", JsonValue::Type::Object, "an object");
    for (const auto& [name, value] : factors.as_object()) {
        const Fixed factor = file.geometry(value, "unit_factors." + name, Fixed::from_ratio(1, 10), Fixed::from_int(4));
        // A key that names no unit of the catalog is left out: that unit is not in this game.
        if (const auto type = unit_type_from_key(name)) result.unit_factors[*type] = factor;
    }
    return result;
}

}  // namespace rts::content
