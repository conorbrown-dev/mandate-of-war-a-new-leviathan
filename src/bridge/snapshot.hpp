#pragma once

// Snapshots: what the simulation says is true at the end of a tick, copied out once, as plain
// arrays, for the presentation to draw.
//
// The presentation never walks the world. The bridge captures one WorldSnapshot per tick (a struct of
// arrays, one row per live unit, ascending by id) and keeps the last two. A frame is drawn from
// them: each unit is blended from its pose in the previous snapshot to its pose in the current
// one by how far the frame clock is into the next tick, so motion is smooth at any frame rate
// and the picture runs up to one tick behind the simulation. One capture a tick replaces several
// per-unit queries a frame, and every column describes the same tick.
//
// Floats are fine here: this is display. Nothing in a snapshot is read back into the simulation.

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "simulation/simulation.hpp"

namespace rts::bridge {

enum SnapshotFlag : uint8_t {
    kFlagAirborne = 1,   // an aircraft that is not on the ground, queued for take-off or crashed
    kFlagMoving = 2,     // has a move order
    kFlagDead = 4,
};

struct WorldSnapshot {
    uint32_t tick = 0;
    std::vector<int32_t> ids;          // ascending, unique
    std::vector<uint8_t> faction;
    std::vector<int16_t> type;         // unit type id, -1 when the entity has none
    std::vector<float> x, y;           // world position
    std::vector<float> heading;        // radians, as the simulation keeps it
    std::vector<float> health, max_health;
    std::vector<uint8_t> flags;        // SnapshotFlag bits
    std::vector<float> approach;       // three per row: altitude, pitch, bank; altitude -1 means none

    size_t size() const { return ids.size(); }
    // The row of an entity id, or -1.
    int index_of(int32_t id) const;
    void clear();
};

struct Pose {
    float x = 0.0f, y = 0.0f, heading = 0.0f;
};

// A unit that moved farther than this between two snapshots (it spawned, was teleported or
// fast-forwarded) is drawn at its new place at once instead of sliding across the map.
inline constexpr float kSnapDistance = 60.0f;

// `from + (to - from) * t` along the shorter way round the circle.
float blend_angle(float from, float to, float t);
// The pose `t` (0 to 1) of the way from `from` to `to`; `to` itself if the unit jumped.
Pose blend_pose(const Pose& from, const Pose& to, float t);

// A landing aircraft's pose for drawing: height above ground in metres, then pitch and bank in
// radians either side of zero. An altitude of -1 means the unit has no approach pose.
struct ApproachPose {
    float altitude = -1.0f, pitch = 0.0f, bank = 0.0f;
};
ApproachPose approach_of(const Simulation& simulation, EntityId entity);

// Fills `out` (reusing its storage) with every unit that has a faction, ascending by id.
void capture(Simulation& simulation, WorldSnapshot& out);

// Poses for a list of ids the presentation asked about, in that order. For an id that is not in
// the snapshot the pose is read live (and `present` says whether it exists at all).
struct PresentedPoses {
    uint32_t tick = 0;
    double fraction = 0.0;
    std::vector<float> x, y;           // blended
    std::vector<float> latest_x, latest_y;   // the current tick's position, not blended
    std::vector<float> heading;        // blended along the shortest arc
    std::vector<float> approach;       // three per id, blended; altitude -1 means none
    std::vector<uint8_t> airborne;
    std::vector<uint8_t> present;      // 1 when the entity exists
};

class SnapshotHistory {
public:
    explicit SnapshotHistory(Simulation& simulation) : simulation_(simulation) {}

    // Records the world as it is now. If a tick has run since the last capture the old current
    // snapshot becomes the previous one; if not, the current one is refreshed in place and the
    // previous one is left alone.
    void capture();
    // Captures if a tick has run, or an entity was made or destroyed, since the last capture (or
    // there has been none); otherwise does nothing. Cheap to call every frame.
    void refresh();
    // A new match: forget both snapshots and every pending change.
    void reset();

    const WorldSnapshot& current() const { return current_; }
    const WorldSnapshot& previous() const { return previous_; }

    // Blended poses for `ids`, `fraction` (0 to 1) of the way from the previous snapshot to the
    // current one. Captures first if a tick has run since the last capture.
    void poses(std::span<const int32_t> ids, double fraction, PresentedPoses& out);

    // Entities that appeared and ids that disappeared since the last take, accumulated across
    // captures so a presentation that skips a frame misses nothing. Taking clears the list.
    std::vector<int32_t> take_added();
    std::vector<int32_t> take_removed();

private:
    void note_changes(const WorldSnapshot& before, const WorldSnapshot& after);

    Simulation& simulation_;
    WorldSnapshot previous_, current_, scratch_;
    bool have_current_ = false;
    uint64_t epoch_ = 0;                     // the simulation's entity epoch at the last capture
    std::vector<int32_t> added_, removed_;   // each ascending, unique
};

}  // namespace rts::bridge
