#include "fog_of_war/vision_refresh_system.hpp"

#include <algorithm>
#include <array>
#include <set>
#include <utility>
#include <vector>

#include "data/balance_rules.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/number_types.hpp"
#include "simulation/transport_timing.hpp"
#include "units/unit_roster.hpp"

namespace rts::fog {

namespace {
void update_sightings(const VisionRefreshWorld& w, FactionId faction) {
    auto& log = w.sight.sightings[static_cast<size_t>(faction)];
    for (auto& [id, sighting] : log) {
        (void)id;
        sighting.in_view = false;
    }
    for (const auto entity : seen_enemies(w.view, faction)) {
        if (w.view.components.get_component<Aircraft>(entity)) continue;
        const auto* position = w.view.components.get_component<Position>(entity);
        const auto* data = w.view.components.get_component<UnitData>(entity);
        // Command posts carry generic unit data, but a found one stays found.
        const bool mobile = data && data->speed > Fixed::zero() && entity != w.match.player_post && entity != w.match.enemy_post;
        log[entity] = {position->x, position->y, data ? data->unit_type : -1, w.radio.tick, mobile, true};
    }
    for (auto it = log.begin(); it != log.end();) {
        const auto& sighting = it->second;
        const bool seen_gone = !sighting.in_view && units::is_dead(w.view.components, it->first) && w.sight.vision.visible(faction, sighting.x, sighting.y);
        const bool checked = !sighting.in_view && w.sight.vision.visible(faction, sighting.x, sighting.y) &&
                             has_unit_near(w.view, faction, sighting.x, sighting.y, balance_rules().sight.sighting_checked_radius);
        const bool stale = !sighting.in_view && sighting.mobile && w.radio.tick - sighting.tick > balance_rules().sight.sighting_memory_ticks;
        it = seen_gone || checked || stale ? log.erase(it) : std::next(it);
    }
}

// Runs on the vision refresh, over aircraft only. A side is told once when
// hostile aircraft enter its own sight, however many there are.
void update_air_threat_reports(const VisionRefreshWorld& w) {
    std::array<int, kSideCount> counts{};
    std::array<Fixed, kSideCount> sum_x{}, sum_y{};
    for (const auto entity : w.view.components.view<Aircraft, Position, Faction>(w.view.entities.get_entities())) {
        if (!is_airborne(w.view.components, entity) || units::is_dead(w.view.components, entity)) continue;
        const auto* position = w.view.components.get_component<Position>(entity);
        const auto owner = w.view.components.get_component<Faction>(entity)->faction_id;
        for (size_t side = 0; side < kSideCount; ++side) {
            const auto viewer = static_cast<FactionId>(side);
            if (viewer == owner || !w.sight.vision.visible_in_sky(viewer, position->x, position->y)) continue;
            ++counts[side];
            sum_x[side] += position->x;
            sum_y[side] += position->y;
        }
    }
    for (size_t side = 0; side < kSideCount; ++side) {
        auto& threat = w.radio.events.air_threats[side];
        if (counts[side] > 0) {
            if (!threat.active) {
                presentation::record_radio_event(w.radio, RadioEventKind::AIR_HOSTILE_INBOUND, static_cast<FactionId>(side),
                                   mow::sim::mul_div(sum_x[side], 1, counts[side]),
                                   mow::sim::mul_div(sum_y[side], 1, counts[side]), counts[side]);
            }
            threat.active = true;
            threat.last_seen_tick = w.radio.tick;
        } else if (threat.active && w.radio.tick - threat.last_seen_tick >= kAirThreatClearTicks) {
            threat.active = false;
        }
    }
}
}  // namespace

void configure_sight_grids(SightState& sight, const TheaterState& theater) {
    // (A theatre that was never sized is sight-mapped at 40 km.)
    const Fixed width = theater.width > Fixed::zero() ? theater.width : Fixed::from_int(40000);
    const Fixed height = theater.height > Fixed::zero() ? theater.height : Fixed::from_int(40000);
    sight.vision.configure(width, height);
    sight.intel.configure(width, height);
}

void sample_sight_terrain(SightState& sight, const Terrain& terrain) {
    // KEPT AT SINGLE PRECISION: the sight grids hold each height as a float did, which rounds the
    // last places of ground above 256 m. What is lit over real ground is pinned, and turns on it.
    const auto at = [&terrain](Fixed x, Fixed y) { return transport::single_rounded(terrain.height_at(x, y)); };
    sight.vision.sample_terrain(at);
    sight.intel.sample_terrain(at);
    sight.terrain_revision = terrain.revision();
}

void refresh_vision(const VisionRefreshWorld& w) {
    if (w.sight.terrain_revision != w.terrain.revision()) sample_sight_terrain(w.sight, w.terrain);
    w.sight.vision.clear();
    w.sight.intel.clear();
    for (const auto& source : w.sight.sources) w.sight.vision.reveal(source.faction, source.x, source.y, source.radius, source.eye_height);
    for (const auto entity : w.view.components.view<Position, Faction>(w.view.entities.get_entities())) {
        const auto* sensor = w.view.components.get_component<UnitData>(entity);
        const auto* health = w.view.components.get_component<Health>(entity);
        if (!sensor || (sensor->view_range <= Fixed::zero() && sensor->intel_range <= Fixed::zero()) ||
            (health && (health->is_dead || health->current <= Amount::zero()))) continue;
        const auto* position = w.view.components.get_component<Position>(entity);
        const Fixed at_x = position->x, at_y = position->y;
        w.sight.intel.reveal(w.view.components.get_component<Faction>(entity)->faction_id,
                          at_x, at_y, sensor->intel_range,
                          is_airborne(w.view.components, entity) ? balance_rules().structures.observers.aircraft_eye_height : balance_rules().structures.observers.ground_eye_height);
        w.sight.vision.reveal(w.view.components.get_component<Faction>(entity)->faction_id, at_x, at_y, sensor->view_range,
                           is_airborne(w.view.components, entity) ? balance_rules().structures.observers.aircraft_eye_height : balance_rules().structures.observers.ground_eye_height);
    }
    for (const EntityId post : {w.match.player_post, w.match.enemy_post}) {
        const auto* faction = w.view.components.get_component<Faction>(post);
        if (faction) update_sightings(w, faction->faction_id);
    }
    // Radar grants current anonymous contacts, not identity, sight or a lock.
    for (size_t side = 0; side < w.sight.radar_contacts.size(); ++side) {
        auto& contacts = w.sight.radar_contacts[side];
        contacts.clear();
        std::set<std::pair<int, int>> cells;
        const auto faction = static_cast<FactionId>(side);
        for (const auto entity : w.view.entities.get_entities()) {
            const auto* owner = w.view.components.get_component<Faction>(entity);
            const auto* position = w.view.components.get_component<Position>(entity);
            if (!owner || !position || owner->faction_id == faction || units::is_dead(w.view.components, entity) ||
                is_watched(w.view, faction, entity, position->x, position->y) ||
                submerged_detection_range(w.view.components, entity) > Fixed::zero()) continue;   // radar finds no submerged boat
            const Fixed at_x = position->x, at_y = position->y;
            const bool detected = is_airborne(w.view.components, entity) ? w.sight.intel.visible_in_sky(faction, at_x, at_y)
                                                      : w.sight.intel.visible(faction, at_x, at_y);
            if (detected) cells.emplace(static_cast<int>(motion::grid_cell(position->x, VisionMap::kCellSize)),
                                        static_cast<int>(motion::grid_cell(position->y, VisionMap::kCellSize)));
        }
        for (const auto& [x,y] : cells) contacts.push_back({Fixed::from_int(x * 100 + 50), Fixed::from_int(y * 100 + 50)});
    }
    update_air_threat_reports(w);
    ++w.sight.revision;
}

void vision_refresh_system(const VisionRefreshWorld& w) {
    if (w.sight.active && w.radio.tick % balance_rules().sight.refresh_ticks == 0) refresh_vision(w);
}

}  // namespace rts::fog
