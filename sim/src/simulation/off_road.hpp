#pragma once

#include <map>

#include "ecs/components/factions.hpp"
#include "simulation/number_types.hpp"

namespace rts {

// How driving off the road wears a unit and what it costs. All Fixed since S15; the unit factors
// are an ordered map so that walking them can never depend on the standard library.
struct OffRoadSettings {
    Fixed wear_per_meter = Fixed::from_ratio(2, 100);
    Fixed road_wear_multiplier = Fixed::from_ratio(8, 100);
    Fixed energy_per_meter = Fixed::from_ratio(15, 1000);
    Fixed material_per_meter = Fixed::from_ratio(4, 1000);
    Fixed speed_penalty_per_wear = Fixed::from_ratio(6, 1000);
    Fixed maximum_speed_penalty = Fixed::from_ratio(45, 100);
    std::map<UnitType, Fixed> unit_factors;
};

// The figures built into the simulation, which a data file may change one by one.
OffRoadSettings default_off_road_settings();
const OffRoadSettings& get_off_road_settings();
// A unit type's wear factor (1 when it has none).
Fixed off_road_unit_factor(UnitType unit_type);
// What driving `distance` metres adds: metres x the amount per metre x the factors for the ground,
// a road march and the kind of unit, multiplied exactly and rounded once to a millionth. Nothing for
// a negative figure.
Amount off_road_cost(Fixed distance, Fixed per_meter, Fixed ground_factor, Fixed march_factor, Fixed unit_factor);

} // namespace rts
