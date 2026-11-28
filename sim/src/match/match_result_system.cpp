#include "match/match_result_system.hpp"

#include <algorithm>

#include "economy/site_status.hpp"
#include "units/unit_roster.hpp"

namespace rts::matchflow {

void match_result_system(const MatchResultWorld& w) {
    if (w.match.result != -1 || w.match.player_post == INVALID_ENTITY) return;
    const bool player_lost = units::is_dead(w.components, w.match.player_post);
    const bool enemy_lost = units::is_dead(w.components, w.match.enemy_post);
    if (player_lost || enemy_lost) {
        w.match.result = player_lost == enemy_lost ? 2 : player_lost ? 1 : 0;
        w.match.victory_reason = 0;
        return;
    }
    if (w.match.key_sites.empty()) return;
    w.match.key_sites_held.fill(0);
    const auto count_owned = [&w](EntityId id, int owner) {
        if (owner >= 0 && static_cast<size_t>(owner) < w.match.key_sites_held.size() &&
            std::binary_search(w.match.key_sites.begin(), w.match.key_sites.end(), id))
            ++w.match.key_sites_held[static_cast<size_t>(owner)];
    };
    for (const auto& site : economy::material_sites(w.production, w.sites, w.components)) count_owned(site.id, site.owner);
    for (const auto& depot : economy::fuel_depots(w.production, w.fuel, w.components)) count_owned(depot.id, depot.owner);
    for (const auto faction : {w.match.player_faction, w.match.enemy_faction}) {
        const size_t index = static_cast<size_t>(faction);
        if (index >= w.match.key_site_hold_ticks.size()) continue;
        w.match.key_site_hold_ticks[index] = w.match.key_sites_held[index] >= w.match.key_sites_required
            ? w.match.key_site_hold_ticks[index] + 1 : 0;
    }
    const bool player_held = w.match.key_site_hold_ticks[static_cast<size_t>(w.match.player_faction)] >= w.match.key_site_hold_ticks_required;
    const bool enemy_held = w.match.key_site_hold_ticks[static_cast<size_t>(w.match.enemy_faction)] >= w.match.key_site_hold_ticks_required;
    if (player_held || enemy_held) {
        w.match.result = player_held == enemy_held ? 2 : player_held ? 0 : 1;
        w.match.victory_reason = 1;
    }
}

}  // namespace rts::matchflow
