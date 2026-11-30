#include "territory/zones.hpp"

#include <array>

namespace rts::territory {

void assign_zone(TerritoryState& state, Fixed x, Fixed y, Fixed radius, ZoneType zone_type, FactionId faction) {
    ZoneData zone;
    zone.center_x = x;
    zone.center_y = y;
    zone.radius = radius;
    zone.type = zone_type;
    zone.state = TerritorialControlState::NEUTRAL;
    zone.controlling_faction = faction;
    zone.entry_tick = 0;
    state.zones.push_back(zone);
}

bool can_progress_to(ZoneType from, ZoneType to) {
    constexpr std::array valid_progression = {
        ZoneType::RECONZONE,
        ZoneType::SEIZUREZONE,
        ZoneType::SECUREZONE,
        ZoneType::CONSOLIDATIONZONE,
        ZoneType::ESTABLISHMENTZONE,
        ZoneType::FOBZONE,
        ZoneType::LOGISTICSZONE,
        ZoneType::HELIPADZONE
    };
    
    int from_idx = static_cast<int>(from);
    int to_idx = static_cast<int>(to);
    
    if (from_idx < 0 || from_idx >= static_cast<int>(valid_progression.size()) ||
        to_idx < 0 || to_idx >= static_cast<int>(valid_progression.size())) {
        return false;
    }
    
    return to_idx == from_idx + 1;
}

Amount zone_progress_rate(ZoneType zone, FactionId /*faction*/) {
    // Faction-specific modifiers
    // TODO: Implement faction-specific progress rates

    // Zone-specific rates
    switch (zone) {
        case ZoneType::RECONZONE:
            return Amount::from_ratio(15, 10);   // Recon is fast
        case ZoneType::SEIZUREZONE:
            return Amount::from_ratio(8, 10);    // Seizure is slow (combat required)
        case ZoneType::SECUREZONE:
            return Amount::from_ratio(12, 10);   // Securing is moderately fast
        case ZoneType::CONSOLIDATIONZONE:
            return Amount::from_ratio(6, 10);    // Consolidation requires infrastructure
        case ZoneType::ESTABLISHMENTZONE:
            return Amount::from_ratio(5, 10);    // Establishment is slowest
        default:
            return Amount::one();
    }
}

}  // namespace rts::territory
