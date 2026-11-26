#pragma once

#include <cstdint>
#include <vector>

#include "ecs/entity.hpp"
#include "ecs/components/factions.hpp"
#include "simulation/coord.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

// All Fixed since S15: a road's numbers are held and compared exactly, the same on every machine.
struct RoadSettings {
    Fixed width = Fixed::from_int(18);
    Fixed material_cost = Fixed::from_int(180);
    Fixed construction_time_base_seconds = Fixed::from_int(8);
    Fixed construction_time_per_meter = Fixed::from_ratio(1, 300);
    Fixed traversal_cost = Fixed::from_ratio(68, 100);
};

const RoadSettings& get_road_settings();

struct RoadSegment {
    uint32_t id = 0;
    EntityId engineer = INVALID_ENTITY;
    FactionId owner = FactionId::ELITE_PRECISION;
    Fixed start_x, start_y, end_x, end_y;
    Fixed width = Fixed::from_int(18);
    Fixed build_progress;                                  // 0 to 1
    Fixed build_time_seconds = Fixed::from_int(10);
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

    bool queue(EntityId engineer, FactionId owner, Coord start_x, Coord start_y,
               Coord end_x, Coord end_y, Coord build_time_seconds);
    // A finished road that belongs to nobody (scenery the map starts with).
    bool add_completed(Coord start_x, Coord start_y, Coord end_x, Coord end_y, Coord width);
    // Advances every road under construction by delta_ms of build time (one tick is 50).
    std::vector<RoadSegment> update(Coord delta_ms);
    void reset();

    const std::vector<RoadSegment>& segments() const { return segments_; }

private:
    bool queue_fixed(EntityId engineer, FactionId owner, Fixed start_x, Fixed start_y,
                     Fixed end_x, Fixed end_y, Fixed build_time_seconds);

    uint32_t next_id_ = 1;
    std::vector<RoadSegment> segments_;
};

} // namespace rts
