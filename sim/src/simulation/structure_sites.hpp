#pragma once

#include <array>
#include <cstdint>

#include "simulation/number_types.hpp"
#include "simulation/legacy_single.hpp"

namespace rts {

// Queue job that levels ground before the structure it serves is built.
inline constexpr uint8_t EARTHWORKS_JOB = 4;
inline constexpr Fixed kCommandPostFootprintX = Fixed::from_int(56);
inline constexpr Fixed kCommandPostFootprintY = Fixed::from_int(42);

struct StructureSiteRules {
    Fixed footprint_x;
    Fixed footprint_y;
    // Ground inside these limits takes the structure as it stands. A slope is rise over run, held
    // as exact millionths (0.45 has no exact binary fraction).
    Amount direct_slope;
    Fixed direct_height_variation;
    // Ground inside these limits can be levelled first. Beyond them it is a
    // cliff or mountainside and stays unbuildable.
    Amount earthworks_slope;
    Fixed earthworks_height_variation;
    // For each metre of mean depth to be cut or filled.
    Amount earthworks_material_per_meter;
    Amount earthworks_fuel_per_meter;
};

constexpr StructureSiteRules structure_site_rules(uint8_t structure_type) {
    switch (structure_type) {
        case 0: // outpost
        case 1: // radar
        case 3: // floodlight
            return {Fixed::from_int(60), Fixed::from_int(60), Amount::from_raw(450000), Fixed::from_int(80),
                    Amount::from_raw(700000), Fixed::from_int(200), Amount::from_int(6), Amount::from_int(4)};
        case 2: // airfield
            return {Fixed::from_int(250), Fixed::from_int(750), Amount::from_raw(400000), Fixed::from_int(180),
                    Amount::from_raw(700000), Fixed::from_int(300), Amount::from_int(12), Amount::from_int(8)};
        default:
            return {};
    }
}

// Sight from a finished structure, in metres. The Radar Mast is the long watch.
constexpr Fixed structure_view_range(uint8_t structure_type) {
    switch (structure_type) {
        case 0: return Fixed::from_int(400);   // outpost
        case 1: return Fixed::from_int(3000);  // radar
        case 2: return Fixed::from_int(500);   // airfield
        case 3: return Fixed::from_int(300);   // floodlight
        default: return Fixed::zero();
    }
}

// What a finished structure draws from its side's power grid, in megawatts.
constexpr Amount structure_power_demand(uint8_t structure_type) {
    switch (structure_type) {
        case 0: return Amount::from_int(5);   // outpost
        case 1: return Amount::from_int(15);  // radar
        case 2: return Amount::from_int(25);  // airfield
        case 3: return Amount::from_int(2);   // floodlight
        default: return Amount::zero();
    }
}

inline constexpr Fixed kCommandPostViewRange = Fixed::from_int(400);

// How far above the ground each kind of observer looks from, so a tall mast sees
// over rises that hide a tank. Aircraft see over nearly everything.
inline constexpr Fixed kGroundEyeHeight = Fixed::from_int(4);
inline constexpr Fixed kAircraftEyeHeight = Fixed::from_int(1500);
inline constexpr Fixed kCommandPostEyeHeight = Fixed::from_int(15);

inline constexpr Fixed structure_eye_height(uint8_t structure_type) {
    switch (structure_type) {
        case 1: return Fixed::from_int(40); // radar mast
        case 2: return Fixed::from_int(15); // airfield tower
        case 3: return Fixed::from_int(15); // floodlight
        default: return Fixed::from_int(20); // forward outpost
    }
}

inline constexpr Amount kEarthworksBaseMaterial = Amount::from_int(40);
inline constexpr Amount kEarthworksBaseFuel = Amount::from_int(30);

// The heights sampled over a footprint: five rows of five, row by row.
using SiteHeights = std::array<Fixed, 25>;

// How long levelling takes, in seconds: 6 s and 2 s for each metre of mean depth, at most 90 s.
// The figure is the old single-precision one, step for step (the heights summed and divided as
// singles), because the tick the earthworks finish on depends on its last bits. It is used for
// that timer only; the pad and the price are worked out exactly.
inline legacy::Single earthworks_seconds(const SiteHeights& heights) {
    using legacy::Single;
    const Single count = Single::from_int(25);
    Single total;
    for (const Fixed height : heights) total = total + Single::from_fixed(height);
    const Single pad = total / count;
    Single depth;
    for (const Fixed height : heights) {
        const Single off = Single::from_fixed(height) - pad;
        depth = depth + (off < Single() ? -off : off);
    }
    const Single seconds = Single::from_int(6) + depth / count * Single::from_int(2);
    const Single longest = Single::from_int(90);
    return seconds < longest ? seconds : longest;
}

struct StructureSite {
    bool buildable = false;
    bool earthworks = false;
    Fixed pad_height;           // the mean of the sampled heights
    Amount material;
    Amount fuel;
    legacy::Single seconds;     // how long the earthworks take
};

} // namespace rts
