#pragma once

#include <cstdint>
#include <vector>

#include "ecs/entity.hpp"
#include "ecs/components/factions.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

struct RoadSettings {
    float width = 18.0f;
    float material_cost = 180.0f;
    float construction_time_base_seconds = 8.0f;
    float construction_time_per_meter = 1.0f / 300.0f;
    float traversal_cost = 0.68f;
};

const RoadSettings& get_road_settings();

struct RoadSegment {
    uint32_t id = 0;
    EntityId engineer = INVALID_ENTITY;
    FactionId owner = FactionId::ELITE_PRECISION;
    float start_x = 0.0f;
    float start_y = 0.0f;
    float end_x = 0.0f;
    float end_y = 0.0f;
    float width = 18.0f;
    float build_progress = 0.0f;
    float build_time_seconds = 10.0f;
    std::vector<uint32_t> connected_segments;
    bool completed = false;
};

class RoadNetwork {
public:
    // Every field that can change what happens next, in a fixed order, for the
    // full-state hash and save files. See src/simulation/manager_state.cpp.
    void write(mow::sim::ByteWriter& out) const;
    // The mirror of write(): replaces this state from bytes. False (state unspecified, the
    // caller discards it) when the buffer is short or names something that cannot exist.
    bool read(mow::sim::ByteReader& in);

    bool queue(EntityId engineer, FactionId owner, float start_x, float start_y,
               float end_x, float end_y, float build_time_seconds);
    // A finished road that belongs to nobody (scenery the map starts with).
    bool add_completed(float start_x, float start_y, float end_x, float end_y, float width);
    std::vector<RoadSegment> update(float delta_ms);
    void reset();

    const std::vector<RoadSegment>& segments() const { return segments_; }

private:
    uint32_t next_id_ = 1;
    std::vector<RoadSegment> segments_;
};

} // namespace rts
