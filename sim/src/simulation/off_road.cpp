#include "simulation/off_road.hpp"

#include "data/definition_source.hpp"

namespace rts {

OffRoadSettings default_off_road_settings() {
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
    return result;
}

const OffRoadSettings& get_off_road_settings() {
    static const OffRoadSettings settings = definition_source().off_road_settings();
    return settings;
}

Fixed off_road_unit_factor(UnitType unit_type) {
    const auto& factors = get_off_road_settings().unit_factors;
    const auto it = factors.find(unit_type);
    return it == factors.end() ? Fixed::one() : it->second;
}

Amount off_road_cost(Fixed distance, Fixed per_meter, Fixed ground_factor, Fixed march_factor, Fixed unit_factor) {
    using mow::sim::detail::muldiv_u64;
    const auto raw = [](Fixed value) { return value > Fixed::zero() ? static_cast<std::uint64_t>(value.raw()) : 0u; };
    if (raw(distance) == 0 || raw(per_meter) == 0 || raw(ground_factor) == 0 || raw(march_factor) == 0 ||
        raw(unit_factor) == 0) return Amount::zero();
    constexpr std::uint64_t kOne = static_cast<std::uint64_t>(Fixed::kOneRaw);
    constexpr std::uint64_t kBinary32 = kOne * kOne;
    // A step that does not fit answers all ones, and a later division would shrink it again.
    bool too_big = false;
    const auto scaled_by = [&too_big](std::uint64_t a, std::uint64_t b, std::uint64_t over) {
        const std::uint64_t result = muldiv_u64(a, b, over);
        too_big = too_big || result == UINT64_MAX;
        return result;
    };
    // The three factors, in 2^-32ths; then distance x rate x factors the same way; then millionths.
    const std::uint64_t factors = scaled_by(scaled_by(raw(ground_factor), raw(march_factor), 1), raw(unit_factor), kOne);
    const std::uint64_t metres_by_rate = scaled_by(raw(distance), raw(per_meter), 1);
    const std::uint64_t scaled = scaled_by(metres_by_rate, factors, kBinary32);
    const std::uint64_t millionths = scaled_by(scaled, static_cast<std::uint64_t>(Amount::kOneRaw), kBinary32);
    constexpr auto kMost = static_cast<std::uint64_t>(Amount::kMaxRaw);
    return too_big || millionths > kMost ? Amount::max() : Amount::from_raw(static_cast<std::int64_t>(millionths));
}

} // namespace rts
