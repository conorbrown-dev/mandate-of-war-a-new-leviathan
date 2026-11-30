#include "territory/installations.hpp"

#include <algorithm>

#include "data/balance_rules.hpp"
#include "simulation/motion_math.hpp"

namespace rts {

uint32_t forward_base_ready_ticks() { return balance_rules().forward_base.build_ticks + 1; }

}  // namespace rts

namespace rts::territory {

void add_installation(TerritoryState& state, Fixed x, Fixed y, InstallationType type, FactionId faction) {
    InstallationData installation;
    installation.x = x;
    installation.y = y;
    installation.type = type;
    installation.faction = faction;
    installation.built_tick = 0; // TODO: Replace with actual tick count
    installation.constructing = type == InstallationType::FORWARD_OPERATING_BASE;
    installation.construction_cost = installation.constructing ? balance_rules().forward_base.material_cost : Amount::zero();
    state.installations.push_back(installation);
}

void remove_installation(TerritoryState& state, Fixed x, Fixed y, InstallationType type) {
    state.installations.erase(
        std::remove_if(state.installations.begin(), state.installations.end(),
            [x, y, type](const InstallationData& inst) {
                return motion::closer_than(inst.x - x, inst.y - y, Fixed::one()) && inst.type == type;
            }),
        state.installations.end()
    );
}

InstallationState installation_at(const TerritoryState& state, Fixed x, Fixed y) {
    const Fixed installation_radius = balance_rules().forward_base.installation_radius;

    for (const auto& inst : state.installations) {
        if (motion::within(inst.x - x, inst.y - y, installation_radius)) {
            InstallationState found;
            found.type = inst.type;
            found.active = !inst.constructing;
            found.constructing = inst.constructing;
            found.faction = inst.faction;
            found.construction_progress = !inst.constructing ? Fixed::one()
                : mow::sim::min(Fixed::from_ratio(inst.construction_ticks, balance_rules().forward_base.build_ticks),
                                Fixed::from_raw(Fixed::kOneRaw - 1));
            found.construction_cost = inst.construction_cost;

            // Setup bonuses based on installation type
            const InstallationBonusRules& bonus = balance_rules().installations;
            switch (inst.type) {
                case InstallationType::COMMAND_POST:
                    found.production_bonus = bonus.command_post_production;
                    found.defense_bonus = bonus.command_post_defense;
                    found.view_range_bonus = bonus.command_post_view_range_bonus;
                    break;
                case InstallationType::FORWARD_OPERATING_BASE:
                    found.production_bonus = bonus.forward_base_production;
                    found.defense_bonus = bonus.forward_base_defense;
                    found.provides_logsitics = true;
                    break;
                case InstallationType::LOGISTICS_HUB:
                    found.production_bonus = bonus.logistics_hub_production;
                    found.provides_logsitics = true;
                    break;
                case InstallationType::DEFENSIVE_BATTERY:
                    found.defense_bonus = bonus.defensive_battery_defense;
                    break;
                case InstallationType::AIRFIELD:
                    found.supports_air_operations = true;
                    break;
                case InstallationType::NAVAL_BASE:
                    found.supports_naval_operations = true;
                    break;
                default:
                    break;
            }
            
            return found;
        }
    }
    
    return InstallationState{};
}

std::vector<ActiveInstallation> active_installations(const TerritoryState& state) {
    std::vector<ActiveInstallation> result;
    for (const auto& inst : state.installations) {
        if (!inst.constructing) result.push_back({inst.x, inst.y, inst.type, inst.faction});
    }
    return result;
}

bool has_active_installation(const TerritoryState& state, FactionId faction, InstallationType type) {
    for (const auto& inst : state.installations) {
        if (inst.faction == faction && inst.type == type && !inst.constructing) return true;
    }
    return false;
}

bool active_installation_position(const TerritoryState& state, FactionId faction, InstallationType type, Fixed& x, Fixed& y) {
    for (const auto& inst : state.installations) {
        if (inst.faction == faction && inst.type == type && !inst.constructing) {
            x = inst.x;
            y = inst.y;
            return true;
        }
    }
    return false;
}

size_t active_installation_count(const TerritoryState& state, FactionId faction, InstallationType type) {
    size_t count = 0;
    for (const auto& inst : state.installations) {
        if (inst.faction == faction && inst.type == type && !inst.constructing) ++count;
    }
    return count;
}

bool active_installation_position_near(const TerritoryState& state, FactionId faction, InstallationType type,
                                       Fixed query_x, Fixed query_y, std::optional<Fixed> max_distance,
                                       Fixed& x, Fixed& y) {
    Fixed best_dx, best_dy;
    bool found = false;
    for (const auto& inst : state.installations) {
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

}  // namespace rts::territory
