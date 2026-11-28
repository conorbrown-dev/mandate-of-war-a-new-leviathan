#pragma once

#include <cstdint>
#include <vector>

#include "ecs/entity.hpp"
#include "ecs/components/factions.hpp"
#include "simulation/number_types.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

// All Fixed since S15: a road's numbers are held and compared exactly, the same on every machine.
struct RoadSettings {
    Fixed width = Fixed::from_int(18);
    Amount material_cost = Amount::from_int(180);
    Fixed construction_time_base_seconds = Fixed::from_int(8);
    Fixed construction_time_per_meter = Fixed::from_ratio(1, 300);
    Fixed traversal_cost = Fixed::from_ratio(68, 100);
};

const RoadSettings& get_road_settings();

// How long a road of this length takes to build, in seconds: the base time and a share for each
// metre. The two are summed in single precision, as they always were, because the tick a road is
// finished on depends on the last bits of the sum.
Fixed road_build_seconds(Fixed length);
// The ticks a road of this many seconds takes: each tick adds 50 / (seconds x 1000) of the road,
// rounded to 1/65536, until it is whole. So a long road takes more than twenty ticks a second (964
// for 48 s). 0 for a time that is not above nothing, or so long that a tick adds nothing: never done.
uint32_t road_build_ticks(Fixed seconds);

struct RoadSegment {
    uint32_t id = 0;
    EntityId engineer = INVALID_ENTITY;
    FactionId owner = FactionId::ELITE_PRECISION;
    Fixed start_x, start_y, end_x, end_y;
    Fixed width = Fixed::from_int(18);
    // Progress is whole ticks of work, done_ticks of total_ticks. A road of no ticks never advances.
    uint32_t done_ticks = 0;
    uint32_t total_ticks = 0;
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

    bool queue(EntityId engineer, FactionId owner, Fixed start_x, Fixed start_y,
               Fixed end_x, Fixed end_y, Fixed build_time_seconds);
    // A finished road that belongs to nobody (scenery the map starts with).
    bool add_completed(Fixed start_x, Fixed start_y, Fixed end_x, Fixed end_y, Fixed width);
    // Advances every road under construction by one tick of build time.
    std::vector<RoadSegment> update();
    void reset();

    const std::vector<RoadSegment>& segments() const { return segments_; }

private:
    uint32_t next_id_ = 1;
    std::vector<RoadSegment> segments_;
};

} // namespace rts
