#include "bridge/snapshot.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "ecs/components/aircraft.hpp"
#include "edge/numbers.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::bridge {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

bool aircraft_is_airborne(const Aircraft* aircraft) {
    return aircraft && aircraft->status != Aircraft::Status::ON_GROUND &&
           aircraft->status != Aircraft::Status::QUEUED_FOR_TAKEOFF &&
           aircraft->status != Aircraft::Status::CRASHED;
}

float blend(float from, float to, float t) { return from + (to - from) * t; }

void push_unique_sorted(std::vector<int32_t>& list, int32_t id) {
    const auto at = std::lower_bound(list.begin(), list.end(), id);
    if (at == list.end() || *at != id) list.insert(at, id);
}

void erase_sorted(std::vector<int32_t>& list, int32_t id) {
    const auto at = std::lower_bound(list.begin(), list.end(), id);
    if (at != list.end() && *at == id) list.erase(at);
}

}  // namespace

ApproachPose approach_of(const Simulation& simulation, EntityId entity) {
    Fixed altitude;
    mow::sim::Angle pitch, bank;
    if (!simulation.get_aircraft_approach_pose(entity, altitude, pitch, bank)) return {};
    return {edge::to_float(altitude), edge::radians(pitch), edge::radians(bank)};
}

float blend_angle(float from, float to, float t) {
    float difference = std::fmod(to - from, 2.0f * kPi);
    if (difference > kPi) difference -= 2.0f * kPi;
    if (difference < -kPi) difference += 2.0f * kPi;
    return from + difference * t;
}

Pose blend_pose(const Pose& from, const Pose& to, float t) {
    if (std::hypot(from.x - to.x, from.y - to.y) > kSnapDistance) return to;
    return Pose{blend(from.x, to.x, t), blend(from.y, to.y, t), blend_angle(from.heading, to.heading, t)};
}

int WorldSnapshot::index_of(int32_t id) const {
    const auto at = std::lower_bound(ids.begin(), ids.end(), id);
    return (at != ids.end() && *at == id) ? static_cast<int>(at - ids.begin()) : -1;
}

void WorldSnapshot::clear() {
    tick = 0;
    ids.clear();
    faction.clear();
    type.clear();
    x.clear();
    y.clear();
    heading.clear();
    health.clear();
    max_health.clear();
    flags.clear();
    approach.clear();
}

void capture(Simulation& simulation, WorldSnapshot& out) {
    out.clear();
    out.tick = simulation.simulation_tick();
    auto entities = simulation.get_entity_list();
    std::sort(entities.begin(), entities.end());   // ids are unique, so this is a total order
    const size_t count = entities.size();
    out.ids.reserve(count);
    out.faction.reserve(count);
    out.type.reserve(count);
    out.x.reserve(count);
    out.y.reserve(count);
    out.heading.reserve(count);
    out.health.reserve(count);
    out.max_health.reserve(count);
    out.flags.reserve(count);
    out.approach.reserve(count * 3);

    for (const EntityId entity : entities) {
        FactionId faction;
        if (!simulation.get_unit_faction_id(entity, faction)) continue;   // not a unit or structure of a side
        const auto* data = simulation.component_manager().get_component<UnitData>(entity);
        const auto* aircraft = simulation.component_manager().get_component<Aircraft>(entity);
        Amount current, maximum;
        simulation.get_unit_health(entity, current, maximum);
        const ApproachPose approach = approach_of(simulation, entity);

        uint8_t flags = 0;
        if (aircraft_is_airborne(aircraft)) flags |= kFlagAirborne;
        if (simulation.has_move_target(entity)) flags |= kFlagMoving;
        if (simulation.get_unit_is_dead(entity)) flags |= kFlagDead;

        out.ids.push_back(static_cast<int32_t>(entity));
        out.faction.push_back(static_cast<uint8_t>(faction));
        out.type.push_back(data ? static_cast<int16_t>(data->unit_type) : static_cast<int16_t>(-1));
        out.x.push_back(edge::to_float(simulation.get_unit_x(entity)));
        out.y.push_back(edge::to_float(simulation.get_unit_y(entity)));
        out.heading.push_back(edge::radians(simulation.get_unit_heading(entity)));
        out.health.push_back(edge::to_float(current));
        out.max_health.push_back(edge::to_float(maximum));
        out.flags.push_back(flags);
        out.approach.push_back(approach.altitude);
        out.approach.push_back(approach.pitch);
        out.approach.push_back(approach.bank);
    }
}

void SnapshotHistory::reset() {
    previous_.clear();
    current_.clear();
    scratch_.clear();
    have_current_ = false;
    added_.clear();
    removed_.clear();
}

void SnapshotHistory::note_changes(const WorldSnapshot& before, const WorldSnapshot& after) {
    // Both id lists are ascending: one merge pass finds what appeared and what went.
    size_t i = 0, j = 0;
    while (i < before.ids.size() || j < after.ids.size()) {
        if (j == after.ids.size() || (i < before.ids.size() && before.ids[i] < after.ids[j])) {
            const int32_t gone = before.ids[i++];
            erase_sorted(added_, gone);          // never reported, so never needs reporting gone
            push_unique_sorted(removed_, gone);
        } else if (i == before.ids.size() || after.ids[j] < before.ids[i]) {
            const int32_t fresh = after.ids[j++];
            erase_sorted(removed_, fresh);
            push_unique_sorted(added_, fresh);
        } else {
            ++i;
            ++j;
        }
    }
}

void SnapshotHistory::capture() {
    bridge::capture(simulation_, scratch_);
    epoch_ = simulation_.entity_epoch();
    if (have_current_) note_changes(current_, scratch_);
    else note_changes(WorldSnapshot{}, scratch_);
    if (have_current_ && scratch_.tick != current_.tick) {
        std::swap(previous_, current_);   // a tick passed: what was current is now the past
    } else if (!have_current_) {
        previous_.clear();                // nothing earlier to blend from
    }
    std::swap(current_, scratch_);
    have_current_ = true;
}

void SnapshotHistory::refresh() {
    if (!have_current_ || current_.tick != simulation_.simulation_tick() || epoch_ != simulation_.entity_epoch()) capture();
}

void SnapshotHistory::poses(std::span<const int32_t> ids, double fraction, PresentedPoses& out) {
    // Never older than the last tick, and it knows every entity that exists. (The live read below
    // is only for an id that is asked about and is in no snapshot at all.)
    refresh();
    const float t = static_cast<float>(std::clamp(fraction, 0.0, 1.0));
    const size_t n = ids.size();
    out.tick = current_.tick;
    out.fraction = t;
    out.x.assign(n, 0.0f);
    out.y.assign(n, 0.0f);
    out.latest_x.assign(n, 0.0f);
    out.latest_y.assign(n, 0.0f);
    out.heading.assign(n, 0.0f);
    out.approach.assign(n * 3, 0.0f);
    out.airborne.assign(n, 0);
    out.present.assign(n, 0);

    for (size_t k = 0; k < n; ++k) {
        const int32_t id = ids[k];
        const int row = current_.index_of(id);
        if (row < 0) {
            // Not in the snapshot: an entity made after the capture, or one that is gone.
            const auto entity = static_cast<EntityId>(id);
            FactionId faction;
            if (id <= 0 || !simulation_.get_unit_faction_id(entity, faction)) {
                out.approach[k * 3] = -1.0f;
                continue;
            }
            out.present[k] = 1;
            out.x[k] = out.latest_x[k] = edge::to_float(simulation_.get_unit_x(entity));
            out.y[k] = out.latest_y[k] = edge::to_float(simulation_.get_unit_y(entity));
            out.heading[k] = edge::radians(simulation_.get_unit_heading(entity));
            const ApproachPose approach = approach_of(simulation_, entity);
            out.approach[k * 3] = approach.altitude;
            out.approach[k * 3 + 1] = approach.pitch;
            out.approach[k * 3 + 2] = approach.bank;
            const auto* aircraft = simulation_.component_manager().get_component<Aircraft>(entity);
            out.airborne[k] = aircraft_is_airborne(aircraft) ? 1 : 0;
            continue;
        }
        const auto r = static_cast<size_t>(row);
        const Pose to{current_.x[r], current_.y[r], current_.heading[r]};
        Pose from = to;
        const int before = previous_.index_of(id);
        if (before >= 0) {
            const auto b = static_cast<size_t>(before);
            from = Pose{previous_.x[b], previous_.y[b], previous_.heading[b]};
        }
        const Pose shown = blend_pose(from, to, t);
        out.present[k] = 1;
        out.x[k] = shown.x;
        out.y[k] = shown.y;
        out.latest_x[k] = to.x;
        out.latest_y[k] = to.y;
        out.heading[k] = shown.heading;
        out.airborne[k] = (current_.flags[r] & kFlagAirborne) ? 1 : 0;

        const float altitude = current_.approach[r * 3];
        if (altitude < 0.0f) {
            out.approach[k * 3] = -1.0f;
        } else {
            float f_alt = altitude, f_pitch = current_.approach[r * 3 + 1], f_bank = current_.approach[r * 3 + 2];
            if (before >= 0 && previous_.approach[static_cast<size_t>(before) * 3] >= 0.0f) {
                const auto b = static_cast<size_t>(before) * 3;
                f_alt = previous_.approach[b];
                f_pitch = previous_.approach[b + 1];
                f_bank = previous_.approach[b + 2];
            }
            out.approach[k * 3] = blend(f_alt, altitude, t);
            out.approach[k * 3 + 1] = blend(f_pitch, current_.approach[r * 3 + 1], t);
            out.approach[k * 3 + 2] = blend(f_bank, current_.approach[r * 3 + 2], t);
        }
    }
}

std::vector<int32_t> SnapshotHistory::take_added() {
    std::vector<int32_t> taken;
    taken.swap(added_);
    return taken;
}

std::vector<int32_t> SnapshotHistory::take_removed() {
    std::vector<int32_t> taken;
    taken.swap(removed_);
    return taken;
}

}  // namespace rts::bridge
