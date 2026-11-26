#include "simulation/off_road.hpp"
#include "util/host_io.hpp"

#include <optional>

#include "data/json_parser.hpp"

namespace rts {

const OffRoadSettings& get_off_road_settings() {
    static const OffRoadSettings settings = [] {
        OffRoadSettings result;
        result.unit_factors = {
            {UnitType::ELITE_MAIN_BATTLE_TANK, Fixed::from_ratio(80, 100)},
            {UnitType::ELITE_LONG_RANGE_ARTILLERY, Fixed::from_ratio(110, 100)},
            {UnitType::ELITE_ANTI_AIR, Fixed::one()},
            {UnitType::MASS_SWARM_TANK, Fixed::from_ratio(90, 100)},
            {UnitType::MASS_ASSAULT_VEHICLE, Fixed::from_ratio(120, 100)},
            {UnitType::MASS_ANTI_AIR, Fixed::from_ratio(110, 100)},
            {UnitType::INDUSTRIAL_MBT, Fixed::from_ratio(85, 100)},
            {UnitType::INDUSTRIAL_MISSILE_PLATFORM, Fixed::from_ratio(125, 100)},
            {UnitType::INDUSTRIAL_ENGINEERING, Fixed::from_ratio(135, 100)},
        };
        const auto contents = host_io().read_text(host_io().data_path("off_road.json"));
        if (!contents) return result;
        const auto parsed = data::JsonParser::parse(*contents);
        if (!parsed || parsed->type() != data::JsonValue::Type::Object) return result;
        // The data file is read once, as numbers, and held as Fixed from here on.
        const auto number = [&parsed](const char* key, Fixed fallback) {
            const auto value = parsed->get(key);
            return value && value->type() == data::JsonValue::Type::Number && is_finite(static_cast<Coord>(value->as_number()))
                ? to_fixed(static_cast<Coord>(value->as_number())) : fallback;
        };
        const Fixed zero = Fixed::zero();
        result.wear_per_meter = mow::sim::max(zero, number("wear_per_meter", result.wear_per_meter));
        result.road_wear_multiplier = mow::sim::clamp(number("road_wear_multiplier", result.road_wear_multiplier), zero, Fixed::one());
        result.energy_per_meter = mow::sim::max(zero, number("energy_per_meter", result.energy_per_meter));
        result.material_per_meter = mow::sim::max(zero, number("material_per_meter", result.material_per_meter));
        result.speed_penalty_per_wear = mow::sim::max(zero, number("speed_penalty_per_wear", result.speed_penalty_per_wear));
        result.maximum_speed_penalty = mow::sim::clamp(number("maximum_speed_penalty", result.maximum_speed_penalty), zero, Fixed::from_ratio(9, 10));
        if (const auto factors = parsed->get("unit_factors"); factors && factors->type() == data::JsonValue::Type::Object) {
            for (const auto& [name, value] : factors->as_object()) {
                const auto type = unit_type_from_key(name);
                if (type && value.type() == data::JsonValue::Type::Number && is_finite(static_cast<Coord>(value.as_number()))) {
                    result.unit_factors[*type] = mow::sim::clamp(to_fixed(static_cast<Coord>(value.as_number())),
                                                                 Fixed::from_ratio(1, 10), Fixed::from_int(4));
                }
            }
        }
        return result;
    }();
    return settings;
}

Coord off_road_unit_factor(UnitType unit_type) {
    const auto& factors = get_off_road_settings().unit_factors;
    const auto it = factors.find(unit_type);
    return it == factors.end() ? Coord(1) : to_coord(it->second);
}

} // namespace rts
