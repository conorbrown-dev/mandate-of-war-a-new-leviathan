#pragma once

#include <algorithm>
#include <cstdint>

#include "simulation/coord.hpp"

namespace rts {

// Queue job that levels ground before the structure it serves is built.
inline constexpr uint8_t EARTHWORKS_JOB = 4;
inline constexpr Coord kCommandPostFootprintX = 56.0f;
inline constexpr Coord kCommandPostFootprintY = 42.0f;

struct StructureSiteRules {
    Coord footprint_x = 0.0f;
    Coord footprint_y = 0.0f;
    // Ground inside these limits takes the structure as it stands.
    Coord direct_slope = 0.0f;
    Coord direct_height_variation = 0.0f;
    // Ground inside these limits can be levelled first. Beyond them it is a
    // cliff or mountainside and stays unbuildable.
    Coord earthworks_slope = 0.0f;
    Coord earthworks_height_variation = 0.0f;
    Coord earthworks_material_per_meter = 0.0f;
    Coord earthworks_fuel_per_meter = 0.0f;
};

constexpr StructureSiteRules structure_site_rules(uint8_t structure_type) {
    switch (structure_type) {
        case 0: // outpost
        case 1: // radar
        case 3: // floodlight
            return {60.0f, 60.0f, 0.45f, 80.0f, 0.70f, 200.0f, 6.0f, 4.0f};
        case 2: // airfield
            return {250.0f, 750.0f, 0.40f, 180.0f, 0.70f, 300.0f, 12.0f, 8.0f};
        default:
            return {};
    }
}

// Sight from a finished structure, in metres. The Radar Mast is the long watch.
constexpr Coord structure_view_range(uint8_t structure_type) {
    switch (structure_type) {
        case 0: return 400.0f;  // outpost
        case 1: return 3000.0f; // radar
        case 2: return 500.0f;  // airfield
        case 3: return 300.0f;  // floodlight
        default: return 0.0f;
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

inline constexpr Coord kCommandPostViewRange = 400.0f;

// How far above the ground each kind of observer looks from, so a tall mast sees
// over rises that hide a tank. Aircraft see over nearly everything.
inline constexpr Coord kGroundEyeHeight = 4.0f;
inline constexpr Coord kAircraftEyeHeight = 1500.0f;
inline constexpr Coord kCommandPostEyeHeight = 15.0f;

inline constexpr Coord structure_eye_height(uint8_t structure_type) {
    switch (structure_type) {
        case 1: return 40.0f; // radar mast
        case 2: return 15.0f; // airfield tower
        case 3: return 15.0f; // floodlight
        default: return 20.0f; // forward outpost
    }
}

inline constexpr Coord kEarthworksBaseMaterial = 40.0f;
inline constexpr Coord kEarthworksBaseFuel = 30.0f;
inline constexpr Coord kEarthworksBaseSeconds = 6.0f;
inline constexpr Coord kEarthworksSecondsPerMeter = 2.0f;
inline constexpr Coord kEarthworksMaximumSeconds = 90.0f;

inline Coord earthworks_seconds(Coord mean_depth_meters) {
    return std::min(kEarthworksMaximumSeconds,
        kEarthworksBaseSeconds + mean_depth_meters * kEarthworksSecondsPerMeter);
}

struct StructureSite {
    bool buildable = false;
    bool earthworks = false;
    Coord pad_height = 0.0f;
    Coord material = 0.0f;
    Coord fuel = 0.0f;
    Coord seconds = 0.0f;
};

} // namespace rts
