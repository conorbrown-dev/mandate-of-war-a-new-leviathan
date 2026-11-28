#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

#include "simulation/number_types.hpp"
#include "simulation/legacy_single.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

// Power is carried, not stored. A power station feeds a side only while an
// unbroken chain of lines that side may use joins the station to one of the
// side's loads (its command post). Lines can be captured, cut and repaired.
enum class PowerNodeKind : uint8_t { STATION = 0, JUNCTION = 1, LOAD = 2 };

// Wooden poles serve small loads. Steel pylons run to and from stations, large
// cities and large structures, and cross wide water.
enum class PowerLineKind : uint8_t { WOOD = 0, STEEL = 1 };

// A unit takes, cuts or repairs a line or station when it is this close.
inline constexpr Fixed kPowerWorkRadius = Fixed::from_int(40);

struct PowerLineRules {
    Amount material_base;
    Amount material_per_meter;
    // A repair takes the base time and a second for every so many metres.
    std::int64_t repair_base_seconds = 0;
    std::int64_t repair_metres_per_second = 1;
};

constexpr PowerLineRules power_line_rules(PowerLineKind kind) {
    return kind == PowerLineKind::STEEL
        ? PowerLineRules{Amount::from_int(90), Amount::from_raw(30000), 15, 300}    // 0.03 a metre
        : PowerLineRules{Amount::from_int(30), Amount::from_raw(10000), 8, 500};    // 0.01 a metre
}

struct PowerNode {
    uint32_t id = 0;
    PowerNodeKind kind = PowerNodeKind::JUNCTION;
    Fixed x;
    Fixed y;
    // -1 is civilian: a civilian station feeds any side joined to it.
    int owner = -1;
    Amount output_mw; // stations
    Amount demand_mw; // loads
};

struct PowerLine {
    uint32_t id = 0;
    uint32_t from = 0;
    uint32_t to = 0;
    PowerLineKind kind = PowerLineKind::WOOD;
    // -1 is civilian: any side may draw through it. A side's own line carries
    // power for that side only, so capturing a line denies it to the other.
    int owner = -1;
    bool intact = true;
    // The route from one node to the other, both ends included.
    std::vector<std::array<Fixed, 2>> path;
    // The stretches added up as the old code added them, in single precision: repair times and
    // prices are worked out from this figure. A single of a metre or more is exact in Fixed.
    Fixed length;
    // Where it was cut, for the view's sparks. Valid while not intact.
    Fixed cut_x;
    Fixed cut_y;
    // Above zero while a paid repair is under way.
    uint32_t repair_ticks_left = 0;
    int repair_faction = -1;
};

struct PowerSupply {
    Amount generation_mw;
    Amount demand_mw;
};

class PowerGrid {
public:
    // Every field that can change what happens next, in a fixed order, for the
    // full-state hash and save files. See src/simulation/manager_state.cpp.
    void write(mow::sim::ByteWriter& out) const;
    // The mirror of write(): replaces this state from bytes. False (state unspecified, the
    // caller discards it) when the buffer is short or names something that cannot exist.
    bool read(mow::sim::ByteReader& in);

    static constexpr int kFactions = 3;

    void reset();
    // A match has a grid once its scenario adds a node. Without one the
    // simulation leaves each side's Power state alone.
    bool active() const { return !nodes_.empty(); }

    bool add_node(const PowerNode& node);
    // `via` lists the route's bends between the two nodes, in order.
    bool add_line(uint32_t id, uint32_t from, uint32_t to, PowerLineKind kind, int owner,
                  const std::vector<std::array<Fixed, 2>>& via = {});

    const std::map<uint32_t, PowerNode>& nodes() const { return nodes_; }
    const std::map<uint32_t, PowerLine>& lines() const { return lines_; }
    const PowerNode* node(uint32_t id) const;
    const PowerLine* line(uint32_t id) const;

    bool capture_station(uint32_t id, int faction);
    bool capture_line(uint32_t id, int faction);
    // Cuts the line at the point on it nearest (x, y). A repair under way is lost.
    bool sever_line(uint32_t id, Fixed x, Fixed y);
    bool begin_repair(uint32_t id, int faction);
    // Advances repairs. Returns the lines that came back into service.
    std::vector<uint32_t> update();   // one tick

    // Whole Materials.
    Amount repair_cost(uint32_t id) const;
    // How long a repair takes: the ticks it is counted in, and the figure in seconds for views
    // (which can be a hair under a tick boundary the count goes past).
    uint32_t repair_ticks(uint32_t id) const;
    Fixed repair_seconds(uint32_t id) const;

    // Finished structures draw power wherever they stand.
    void add_structure_demand(int faction, Amount demand_mw);

    PowerSupply supply(int faction) const;
    // Whether this load is joined to a station its side may draw from.
    bool load_powered(uint32_t load_id) const;

    // Distance from a point to the line's route, with the nearest point on it. Nothing if there
    // is no such line.
    std::optional<Fixed> distance_to_line(uint32_t id, Fixed x, Fixed y, Fixed* nearest_x = nullptr,
                                          Fixed* nearest_y = nullptr) const;
    // Points along the route, both ends included, no further apart than `spacing`.
    std::vector<std::array<Fixed, 2>> sample_line(uint32_t id, Fixed spacing) const;

private:
    // A line's repair time in seconds, worked out as the old code did (see legacy_single.hpp):
    // with a rounded 1/300 or 1/500 of a metre, which makes many repairs a tick longer than exact.
    legacy::Single repair_time(const PowerLine& line) const;
    std::vector<uint32_t> stations_reached_from(uint32_t load_id, int faction) const;

    std::map<uint32_t, PowerNode> nodes_;
    std::map<uint32_t, PowerLine> lines_;
    std::array<Amount, kFactions> structure_demand_{};
};

} // namespace rts
