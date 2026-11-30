#include "data/balance_rules.hpp"
#include <algorithm>
#include <array>

#include "territorial_control.hpp"
#include "simulation/number_types.hpp"
#include "simulation/motion_math.hpp"
#include "territory/forward_base_system.hpp"

namespace rts {

void TerritorialControlManager::assign_zone(Fixed x, Fixed y, Fixed radius, ZoneType zone_type, FactionId faction) {
    ZoneData zone;
    zone.center_x = x;
    zone.center_y = y;
    zone.radius = radius;
    zone.type = zone_type;
    zone.state = TerritorialControlState::NEUTRAL;
    zone.controlling_faction = faction;
    zone.entry_tick = 0;
    zones_.push_back(zone);
}

bool TerritorialControlManager::can_progress_to(ZoneType from, ZoneType to) const {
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

Amount TerritorialControlManager::calculate_progress_rate(ZoneType zone, FactionId /*faction*/) const {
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

void TerritorialControlManager::add_installation(Fixed x, Fixed y, InstallationType type, FactionId faction) {
    InstallationData installation;
    installation.x = x;
    installation.y = y;
    installation.type = type;
    installation.faction = faction;
    installation.built_tick = 0; // TODO: Replace with actual tick count
    installation.constructing = type == InstallationType::FORWARD_OPERATING_BASE;
    installation.construction_cost = installation.constructing ? balance_rules().forward_base.material_cost : Amount::zero();
    installations_.push_back(installation);
}

void TerritorialControlManager::remove_installation(Fixed x, Fixed y, InstallationType type) {
    installations_.erase(
        std::remove_if(installations_.begin(), installations_.end(),
            [x, y, type](const InstallationData& inst) {
                return motion::closer_than(inst.x - x, inst.y - y, Fixed::one()) && inst.type == type;
            }),
        installations_.end()
    );
}

InstallationState TerritorialControlManager::get_installation_at(Fixed x, Fixed y) const {
    const Fixed installation_radius = balance_rules().forward_base.installation_radius;

    for (const auto& inst : installations_) {
        if (motion::within(inst.x - x, inst.y - y, installation_radius)) {
            InstallationState state;
            state.type = inst.type;
            state.active = !inst.constructing;
            state.constructing = inst.constructing;
            state.faction = inst.faction;
            state.construction_progress = !inst.constructing ? Fixed::one()
                : mow::sim::min(Fixed::from_ratio(inst.construction_ticks, balance_rules().forward_base.build_ticks),
                                Fixed::from_raw(Fixed::kOneRaw - 1));
            state.construction_cost = inst.construction_cost;

            // Setup bonuses based on installation type
            switch (inst.type) {
                case InstallationType::COMMAND_POST:
                    state.production_bonus = Amount::from_ratio(2, 10);
                    state.defense_bonus = Amount::from_ratio(3, 10);
                    state.view_range_bonus = Fixed::from_int(50);
                    break;
                case InstallationType::FORWARD_OPERATING_BASE:
                    state.production_bonus = Amount::from_ratio(1, 10);
                    state.defense_bonus = Amount::from_ratio(2, 10);
                    state.provides_logsitics = true;
                    break;
                case InstallationType::LOGISTICS_HUB:
                    state.production_bonus = Amount::from_ratio(15, 100);
                    state.provides_logsitics = true;
                    break;
                case InstallationType::DEFENSIVE_BATTERY:
                    state.defense_bonus = Amount::from_ratio(4, 10);
                    break;
                case InstallationType::AIRFIELD:
                    state.supports_air_operations = true;
                    break;
                case InstallationType::NAVAL_BASE:
                    state.supports_naval_operations = true;
                    break;
                default:
                    break;
            }
            
            return state;
        }
    }
    
    return InstallationState{};
}

std::vector<TerritorialControlManager::ActiveInstallation> TerritorialControlManager::active_installations() const {
    std::vector<ActiveInstallation> result;
    for (const auto& inst : installations_) {
        if (!inst.constructing) result.push_back({inst.x, inst.y, inst.type, inst.faction});
    }
    return result;
}

bool TerritorialControlManager::has_active_installation(FactionId faction, InstallationType type) const {
    for (const auto& inst : installations_) {
        if (inst.faction == faction && inst.type == type && !inst.constructing) return true;
    }
    return false;
}

bool TerritorialControlManager::get_active_installation_position(FactionId faction, InstallationType type, Fixed& x, Fixed& y) const {
    for (const auto& inst : installations_) {
        if (inst.faction == faction && inst.type == type && !inst.constructing) {
            x = inst.x;
            y = inst.y;
            return true;
        }
    }
    return false;
}

size_t TerritorialControlManager::active_installation_count(FactionId faction, InstallationType type) const {
    size_t count = 0;
    for (const auto& inst : installations_) {
        if (inst.faction == faction && inst.type == type && !inst.constructing) ++count;
    }
    return count;
}

bool TerritorialControlManager::get_active_installation_position_near(FactionId faction, InstallationType type,
                                                                        Fixed query_x, Fixed query_y,
                                                                        std::optional<Fixed> max_distance,
                                                                        Fixed& x, Fixed& y) const {
    Fixed best_dx, best_dy;
    bool found = false;
    for (const auto& inst : installations_) {
        if (inst.faction != faction || inst.type != type || inst.constructing) continue;
        const Fixed dx = inst.x - query_x;
        const Fixed dy = inst.y - query_y;
        if (max_distance && !motion::within(dx, dy, *max_distance)) continue;
        if (found && motion::squared_less(best_dx, best_dy, dx, dy)) continue;   // strictly further than the best
        best_dx = dx;
        best_dy = dy;
        x = inst.x;
        y = inst.y;
        found = true;
    }
    return found;
}

uint32_t forward_base_ready_ticks() { return balance_rules().forward_base.build_ticks + 1; }

void TerritorialControlManager::reset() {
    zones_.clear();
    installations_.clear();
}

void TerritorialControlManager::update() { territory::forward_base_system(installations_); }

} // namespace rts
