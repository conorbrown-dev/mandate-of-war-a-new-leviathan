#pragma once

#include <array>
#include <cstdint>

#include "data/balance_rules.hpp"
#include "simulation/number_types.hpp"
#include "simulation/legacy_single.hpp"

namespace rts {

// Queue job that levels ground before the structure it serves is built.
inline constexpr uint8_t EARTHWORKS_JOB = 4;

// The figures of one kind of structure, by the number an order names it with; nullptr for a number
// that names none. The figures are data/balance.json's.
inline const StructureKindRules* structure_kind(uint8_t structure_type) {
    const StructureRules& structures = balance_rules().structures;
    switch (structure_type) {
        case 0: return &structures.forward_outpost;
        case 1: return &structures.radar_mast;
        case 2: return &structures.airfield;
        case 3: return &structures.floodlight;
        default: return nullptr;
    }
}

// Where a structure may stand. A number that names no structure has no footprint.
inline StructureSiteRules structure_site_rules(uint8_t structure_type) {
    if (const StructureKindRules* kind = structure_kind(structure_type)) return kind->site;
    return {Fixed::zero(), Fixed::zero(), Amount::zero(), Fixed::zero(),
            Amount::zero(), Fixed::zero(), Amount::zero(), Amount::zero()};
}

// Sight from a finished structure, in metres. The Radar Mast is the long watch.
inline Fixed structure_view_range(uint8_t structure_type) {
    const StructureKindRules* kind = structure_kind(structure_type);
    return kind ? kind->view_range : Fixed::zero();
}

// What a finished structure draws from its side's power grid, in megawatts.
inline Amount structure_power_demand(uint8_t structure_type) {
    const StructureKindRules* kind = structure_kind(structure_type);
    return kind ? kind->power_demand : Amount::zero();
}

// How far above the ground each kind of observer looks from, so a tall mast sees
// over rises that hide a tank. Aircraft see over nearly everything. A number that names no
// structure looks from a forward outpost's height.
inline Fixed structure_eye_height(uint8_t structure_type) {
    const StructureKindRules* kind = structure_kind(structure_type);
    return kind ? kind->eye_height : balance_rules().structures.forward_outpost.eye_height;
}

// The heights sampled over a footprint: five rows of five, row by row.
using SiteHeights = std::array<Fixed, 25>;

// How long levelling takes, in seconds: a base time and so many seconds for each metre of mean
// depth, up to a longest time (balance.json, structures.earthworks).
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
    const EarthworksRules& rules = balance_rules().structures.earthworks;
    const Single seconds = Single::from_int(rules.base_seconds) + depth / count * Single::from_int(rules.seconds_per_meter);
    const Single longest = Single::from_int(rules.longest_seconds);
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
