#include "data/balance_rules.hpp"
#include <algorithm>
#include <array>

#include "territorial_control.hpp"
#include "simulation/number_types.hpp"
#include "simulation/motion_math.hpp"

namespace rts {

namespace {
// Within `reach` of the zone's or query's middle, the edge included. Compared exactly, by squares.
bool in_circle(Fixed dx, Fixed dy, Fixed reach) { return motion::within(dx, dy, mow::sim::abs(reach)); }
// How near an installation must be to a place to bear on its security or its zone.
constexpr Fixed kZoneInstallationReach = Fixed::from_int(10);
}  // namespace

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

void TerritorialControlManager::update_zone_state(Fixed x, Fixed y, Fixed radius, TerritorialControlState state) {
    for (auto& zone : zones_) {
        if (in_circle(zone.center_x - x, zone.center_y - y, radius)) {
            zone.state = state;
            if (state == TerritorialControlState::CLAIMED && zone.entry_tick == 0) {
                zone.entry_tick = 0;
            }
        }
    }
}

ZoneType TerritorialControlManager::get_zone_at(Fixed x, Fixed y) const {
    for (const auto& zone : zones_) {
        if (in_circle(zone.center_x - x, zone.center_y - y, zone.radius)) {
            return zone.type;
        }
    }
    return ZoneType::RECONZONE;
}

TerritorialControlState TerritorialControlManager::get_control_state(Fixed x, Fixed y) const {
    for (const auto& zone : zones_) {
        if (in_circle(zone.center_x - x, zone.center_y - y, zone.radius)) {
            return zone.state;
        }
    }
    return TerritorialControlState::NEUTRAL;
}

FactionId TerritorialControlManager::get_controlling_faction(Fixed x, Fixed y) const {
    for (const auto& zone : zones_) {
        if (in_circle(zone.center_x - x, zone.center_y - y, zone.radius)) {
            return zone.controlling_faction;
        }
    }
    return FactionId::ELITE_PRECISION;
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

bool TerritorialControlManager::has_capability(Entity entity, SeizureCapability capability) const {
    auto it = unit_capabilities_.find(entity.id);
    if (it == unit_capabilities_.end()) {
        return false;
    }
    
    for (auto cap : it->second) {
        if (cap == capability) {
            return true;
        }
    }
    return false;
}

void TerritorialControlManager::assign_capability(Entity entity, SeizureCapability capability) {
    unit_capabilities_[entity.id].push_back(capability);
}

void TerritorialControlManager::remove_capability(Entity entity, SeizureCapability capability) {
    auto it = unit_capabilities_.find(entity.id);
    if (it == unit_capabilities_.end()) {
        return;
    }
    
    auto& caps = it->second;
    caps.erase(
        std::remove(caps.begin(), caps.end(), capability),
        caps.end()
    );
    
    if (caps.empty()) {
        unit_capabilities_.erase(it);
    }
}

void TerritorialControlManager::add_combat_presence(Fixed x, Fixed y, Fixed radius, FactionId /*faction*/) {
    // Zone management already handles this via update_zone_state
    // This method is for explicit combat presence tracking
    update_zone_state(x, y, radius, TerritorialControlState::SECURED);
}

void TerritorialControlManager::remove_combat_presence(Fixed x, Fixed y, Fixed radius, FactionId /*faction*/) {
    // When combat presence is removed, zone may become contested or neutral
    update_zone_state(x, y, radius, TerritorialControlState::CONTESTED);
}

Amount TerritorialControlManager::get_security_score(Fixed x, Fixed y, FactionId faction) const {
    Amount score;
    
    // Check zone state bonuses
    for (const auto& zone : zones_) {
        if (in_circle(zone.center_x - x, zone.center_y - y, zone.radius)) {
            switch (zone.state) {
                case TerritorialControlState::NEUTRAL:
                    score += Amount::from_ratio(1, 10);
                    break;
                case TerritorialControlState::CLAIMED:
                    score += Amount::from_ratio(3, 10);
                    break;
                case TerritorialControlState::SECURED:
                    score += Amount::from_ratio(5, 10);
                    break;
                case TerritorialControlState::CONSOLIDATED:
                    score += Amount::from_ratio(7, 10);
                    break;
                case TerritorialControlState::ESTABLISHED:
                    score += Amount::one();
                    break;
                case TerritorialControlState::CONTESTED:
                    score -= Amount::from_ratio(5, 10);
                    break;
            }
            
            // Friendly faction bonus
            if (zone.controlling_faction == faction) {
                score = mow::sim::product(score, Amount::from_ratio(15, 10));
            }
        }
    }
    
    // Check completed installations only; construction is not yet an active bonus.
    for (const auto& inst : installations_) {
        if (inst.constructing) {
            continue;
        }
        if (motion::within(inst.x - x, inst.y - y, kZoneInstallationReach)) {
            if (inst.faction == faction) {
                switch (inst.type) {
                    case InstallationType::FORWARD_OPERATING_BASE:
                    case InstallationType::LOGISTICS_HUB:
                    case InstallationType::DEFENSIVE_BATTERY:
                        score += Amount::from_ratio(3, 10);
                        break;
                    default:
                        break;
                }
            }
        }
    }
    
     return mow::sim::max(Amount::zero(), score);
}

void TerritorialControlManager::assign_unit_to_zone(Entity entity, Fixed x, Fixed y) {
    // Find the zone that contains this position
    for (auto& zone : zones_) {
        if (in_circle(zone.center_x - x, zone.center_y - y, zone.radius)) {
            // Check if already assigned
            bool already_assigned = false;
            for (auto assigned : zone.assigned_units) {
                if (assigned == entity.id) {
                    already_assigned = true;
                    break;
                }
            }
            if (!already_assigned) {
                zone.assigned_units.push_back(entity.id);
            }
            return;
        }
    }
}

void TerritorialControlManager::remove_unit_from_zone(Entity entity, Fixed x, Fixed y) {
    // Find all zones that contain this position and remove the unit
    for (auto& zone : zones_) {
        if (in_circle(zone.center_x - x, zone.center_y - y, zone.radius)) {
            auto it = std::find(zone.assigned_units.begin(), zone.assigned_units.end(), entity.id);
            if (it != zone.assigned_units.end()) {
                zone.assigned_units.erase(it);
            }
        }
    }
}

void TerritorialControlManager::update_unit_zone_assignment(Entity entity, Fixed x, Fixed y) {
    // Remove from all zones first
    remove_unit_from_zone(entity, x, y);
    
    // Add to current zone
    assign_unit_to_zone(entity, x, y);
}

void TerritorialControlManager::update_zone_progression(Fixed x, Fixed y, Fixed /*radius*/) {
    // Update zones that contain this position
    for (auto& zone : zones_) {
        if (in_circle(zone.center_x - x, zone.center_y - y, zone.radius)) {
            zone.last_update_tick++;
            
            // Recalculate security score based on assigned units
            // TODO: Query unit component for combat strength. Placeholder: each unit adds 1.
            zone.security_score = Fixed::from_int(static_cast<int64_t>(zone.assigned_units.size()));
        }
    }
}

void TerritorialControlManager::process_zone_progression() {
    // Process progression for all zones
    for (auto& zone : zones_) {
        // Check if zone can progress to next type
        ZoneType current_type = zone.type;
        
        // Determine target zone based on state and progress
        ZoneType target_type = current_type;
        
        // Simple progression based on state
        switch (zone.state) {
            case TerritorialControlState::NEUTRAL:
                if (zone.security_score > Fixed::from_int(10)) {
                    zone.state = TerritorialControlState::CLAIMED;
                    zone.state_entry_tick = zone.last_update_tick;
                }
                break;
            case TerritorialControlState::CLAIMED:
                if (zone.security_score > Fixed::from_int(20) && 
                    zone.last_update_tick - zone.state_entry_tick > 100) {
                    zone.state = TerritorialControlState::SECURED;
                    zone.state_entry_tick = zone.last_update_tick;
                }
                break;
            case TerritorialControlState::SECURED:
                if (zone.security_score > Fixed::from_int(30) && 
                    zone.last_update_tick - zone.state_entry_tick > 200) {
                    zone.state = TerritorialControlState::CONSOLIDATED;
                    zone.state_entry_tick = zone.last_update_tick;
                }
                break;
            case TerritorialControlState::CONSOLIDATED: {
                // Check for FOB installation
                bool has_fob = false;
                for (const auto& inst : installations_) {
                    if (motion::within(inst.x - zone.center_x, inst.y - zone.center_y, kZoneInstallationReach) &&
                        inst.type == InstallationType::FORWARD_OPERATING_BASE &&
                        !inst.constructing) {
                        has_fob = true;
                        break;
                    }
                }
                if (has_fob && zone.security_score > Fixed::from_int(40)) {
                    zone.state = TerritorialControlState::ESTABLISHED;
                    zone.state_entry_tick = zone.last_update_tick;
                }
                break;
            }
            case TerritorialControlState::ESTABLISHED: {
                // Check for additional infrastructure
                int installed_count = 0;
                for (const auto& inst : installations_) {
                    if (inst.constructing) {
                        continue;
                    }
                    if (motion::within(inst.x - zone.center_x, inst.y - zone.center_y, kZoneInstallationReach) &&
                        inst.faction == zone.controlling_faction) {
                        installed_count++;
                    }
                }
                if (installed_count >= 3) {
                    zone.state = TerritorialControlState::ESTABLISHED;
                }
                break;
            }
            case TerritorialControlState::CONTESTED:
                if (zone.security_score > Fixed::from_int(15)) {
                    zone.state = TerritorialControlState::SECURED;
                    zone.state_entry_tick = zone.last_update_tick;
                }
                break;
        }
        
        // Update zone type based on progression
        if (can_progress_to(current_type, target_type)) {
            zone.type = target_type;
        }
    }
}

uint32_t forward_base_ready_ticks() { return balance_rules().forward_base.build_ticks + 1; }

void TerritorialControlManager::reset() {
    zones_.clear();
    installations_.clear();
    unit_capabilities_.clear();
}

void TerritorialControlManager::update() {
    // FOB assembly is deliberately manager-owned and deterministic: it counts whole ticks (see
    // forward_base_ready_ticks) to complete a paid construction. The installation remains queryable while
    // constructing, but contributes no active installation bonuses until completion.
    for (auto& installation : installations_) {
        if (!installation.constructing) {
            continue;
        }
        if (++installation.construction_ticks >= forward_base_ready_ticks()) {
            installation.constructing = false;
            installation.built_tick = 1;
        }
    }
}

} // namespace rts
