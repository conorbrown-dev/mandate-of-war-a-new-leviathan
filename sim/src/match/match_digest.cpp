#include "match/match_digest.hpp"

#include <algorithm>

#include "ecs/components/faction.hpp"
#include "ecs/components/weapon.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::matchflow {

uint64_t match_state_hash(const MatchDigestView& w) {
    uint64_t hash = 1469598103934665603ull;
    // FNV-1a over each figure as a 64-bit whole number, its low byte first: the value, never the way
    // this machine or this build lays it out. Fixed and Amount figures go in as their raw counts.
    const auto mix = [&hash](std::int64_t value) {
        auto bits = static_cast<std::uint64_t>(value);
        for (int byte = 0; byte < 8; ++byte, bits >>= 8) {
            hash ^= bits & 255u;
            hash *= 1099511628211ull;
        }
    };
    mix(w.tick);
    auto entities = w.entities.get_entities();
    std::sort(entities.begin(), entities.end());   // total-order: entity ids are unique
    for (const EntityId entity : entities) {
        mix(entity);
        if (const auto* faction = w.components.get_component<Faction>(entity)) mix(static_cast<std::int64_t>(faction->faction_id));
        if (const auto* position = w.components.get_component<Position>(entity)) {
            mix(position->x.raw());
            mix(position->y.raw());
        }
        if (const auto* health = w.components.get_component<Health>(entity)) {
            mix(health->current.raw());
            mix(health->is_dead ? 1 : 0);
        }
    }
    for (const FactionId faction : {FactionId::ELITE_PRECISION, FactionId::MASS_WARFARE, FactionId::INDUSTRIAL_EXPERIMENTAL}) {
        if (const auto* resources = economy::tactical_resources(w.production, construction::faction_storage(w.production, faction))) {
            mix(resources->materials.current.raw());
            mix(resources->fuel.current.raw());
        }
    }
    for (const auto& [id, node] : w.power.nodes()) {
        mix(id);
        mix(node.owner);
    }
    for (const auto& [id, line] : w.power.lines()) {
        mix(id);
        mix(line.owner);
        mix(line.intact ? 1 : 0);
        mix(line.repair_ticks_left);
    }
    mix(w.match.result);
    mix(w.match.victory_reason);
    for (const auto held : w.match.key_sites_held) mix(held);
    for (const auto ticks : w.match.key_site_hold_ticks) mix(ticks);
    return hash;
}

MatchSample sample_factions(const MatchDigestView& w) {
    MatchSample sample;
    sample.tick = w.tick;
    for (const EntityId entity : w.entities.get_entities()) {
        const auto* faction = w.components.get_component<Faction>(entity);
        const auto* data = w.components.get_component<UnitData>(entity);
        const auto* health = w.components.get_component<Health>(entity);
        const auto* position = w.components.get_component<Position>(entity);
        const auto index = faction ? static_cast<size_t>(faction->faction_id) : sample.factions.size();
        if (index >= sample.factions.size() || !data || !position || (health && health->is_dead)) continue;
        auto& summary = sample.factions[index];
        ++summary.units;
        if (data->speed > Fixed::zero() && w.components.get_component<Weapon>(entity) &&
            entity != w.match.player_post && entity != w.match.enemy_post) {
            ++summary.fighters;
            summary.army_x += position->x;
            summary.army_y += position->y;
        }
    }
    for (size_t index = 0; index < sample.factions.size(); ++index) {
        auto& summary = sample.factions[index];
        if (summary.fighters > 0) {
            summary.army_x /= Fixed::from_int(summary.fighters);
            summary.army_y /= Fixed::from_int(summary.fighters);
        }
        if (const auto* resources = economy::tactical_resources(w.production, construction::faction_storage(w.production, static_cast<FactionId>(index)))) {
            summary.materials = resources->materials.current;
        }
    }
    return sample;
}

}  // namespace rts::matchflow
