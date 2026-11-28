// The starting world's layout: villages, public roads, village power feeders and the
// civilian buildings that stand on the ground (and block it). This used to be generated in
// GDScript with Godot's random number generator and pushed in through live calls, so two
// machines could start different worlds. It is now one function of the scenario and the
// layout data, using the project's PCG32 and whole-number draws.
//
// Streams (each is PCG32 seeded from layout.seed + map size, with its own stream number):
//   1 villages, 2 the extra roads, 3 each cluster's buildings (seeded with its own number too).
// Steps, in this order: villages, roads, feeders, buildings.
//
// Distances are compared exactly, in whole numbers. Where a generated figure decides what is drawn
// next from a stream (a village's spread is cut to whole tenths of a metre) or is kept in the world
// (a village centre, a building's place and the ground it blocks), it is still worked out as the
// single-precision arithmetic did (legacy::Single), so the same seed gives the same layout to the
// last bit. Replacing that is a rule change: it would move buildings.
#include <algorithm>
#include <array>
#include <vector>

#include "mow/sim/rng.hpp"
#include "simulation/legacy_single.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/simulation.hpp"
#include "simulation/transport_timing.hpp"

namespace rts {

namespace {

using legacy::Single;
using motion::PlanarPoint;
using Squared = motion::detail::Wide;   // a squared distance, exactly, in raw units

Single single(Fixed value) { return Single::from_fixed(value); }
Single single_int(std::int64_t value) { return Single::from_int(value); }

// Cut to a whole number, toward zero.
std::int64_t truncated(Single value) { return value < Single() ? value.ceil_int() : -(-value).ceil_int(); }

// A Single of metres as Fixed rounded up, or down: exact before the cut, as scaling by 2^16 is.
Fixed rounded_up(Single metres) { return Fixed::from_raw((metres * single_int(Fixed::kOneRaw)).ceil_int()); }
Fixed rounded_down(Single metres) { return -rounded_up(-metres); }

// A place the generator makes. at() is the nearest Fixed, which for 128 m or more from the middle
// of the map is the place itself.
struct Place {
    Single x, y;
    PlanarPoint at() const { return {x.to_fixed(), y.to_fixed()}; }
};

Squared squared_distance(PlanarPoint a, PlanarPoint b) {
    const std::uint64_t dx = motion::magnitude_of(a.x - b.x), dy = motion::magnitude_of(a.y - b.y);
    return motion::detail::wide_add(mow::sim::detail::mul_u64(dx, dx), mow::sim::detail::mul_u64(dy, dy));
}
Squared squared_length(Fixed length) {
    const std::uint64_t raw = motion::magnitude_of(length);
    return mow::sim::detail::mul_u64(raw, raw);
}
bool less(Squared a, Squared b) { return motion::detail::wide_less(a, b); }

bool nearer_than(PlanarPoint a, PlanarPoint b, Fixed distance) { return motion::closer_than(a.x - b.x, a.y - b.y, distance); }

// How many pieces of at most `piece` metres make up the run from a to b.
int pieces_for(PlanarPoint a, PlanarPoint b, int piece) {
    int pieces = 1;
    while (motion::compare_distance(b.x - a.x, b.y - a.y, Fixed::from_int(static_cast<std::int64_t>(pieces) * piece)) > 0) ++pieces;
    return pieces;
}

// The point `step` of `steps` equal steps from a to b.
PlanarPoint between_ends(PlanarPoint a, PlanarPoint b, int step, int steps) {
    return {motion::along(a.x, b.x, step, steps), motion::along(a.y, b.y, step, steps)};
}

// A uniform value in [-extent, extent] metres, in tenths of a metre.
Single symmetric(mow::sim::Pcg32& rng, Single extent) {
    const int tenths = static_cast<int>(truncated(extent * single_int(10)));
    return Single::from_ratio(static_cast<int>(rng.bounded(static_cast<uint32_t>(2 * tenths + 1))) - tenths, 10);
}

// A uniform value in [low, high] metres, in tenths of a metre.
Single between(mow::sim::Pcg32& rng, Fixed low, Fixed high) {
    const int low_tenths = static_cast<int>(truncated(single(low) * single_int(10)));
    const int high_tenths = static_cast<int>(truncated(single(high) * single_int(10)));
    return Single::from_ratio(low_tenths + static_cast<int>(rng.bounded(static_cast<uint32_t>(high_tenths - low_tenths + 1))), 10);
}

struct Village {
    Place center;
    Single spread_x, spread_y;
    int count = 0;
    uint32_t seed = 1;
};

}  // namespace

void Simulation::generate_layout(const ScenarioDefinition& scenario) {
    const LayoutDefinition& layout = scenario.layout;
    world_.layout = LayoutState{};
    const uint64_t seed = layout.seed + static_cast<uint64_t>(layout.map_size_km);

    // Points the layout keeps clear of, in a fixed order: the spawns, the Materials sites and
    // fuel depots, the port quays and the power nodes. The roads link them too.
    std::vector<PlanarPoint> anchors;
    for (const ScenarioSide& side : scenario.sides) anchors.push_back({side.spawn_x, side.spawn_y});
    for (const ScenarioSite::Kind kind : {ScenarioSite::Kind::MATERIALS, ScenarioSite::Kind::FUEL_DEPOT}) {
        for (const ScenarioSite& site : scenario.sites) {
            if (site.kind == kind) anchors.push_back({site.x, site.y});
        }
    }
    for (const ScenarioPort& port : scenario.ports) anchors.push_back({port.quay_x, port.quay_y});
    for (const ScenarioPowerNode& node : scenario.power_nodes) anchors.push_back({node.x, node.y});

    // Transport routes, sampled every 100 m: a blocked cell would make a route invalid.
    std::vector<PlanarPoint> corridor;
    for (const ScenarioRoute& route : scenario.routes) {
        const PlanarPoint entry{route.entry_x, route.entry_y}, terminal{route.terminal_x, route.terminal_y};
        const int steps = pieces_for(entry, terminal, 100);
        for (int step = 0; step <= steps; ++step) corridor.push_back(between_ends(entry, terminal, step, steps));
    }

    // 1. Villages: the authored towns, then generated ones on land, apart from everything.
    std::vector<Village> villages;
    for (const LayoutCluster& cluster : layout.clusters) {
        villages.push_back({{single(cluster.center_x), single(cluster.center_y)}, single(cluster.spread_x),
                            single(cluster.spread_y), cluster.count, cluster.seed});
    }
    Single land_km2;
    for (const ScenarioLandmass& land : scenario.landmasses) land_km2 = land_km2 + single(land.width) * single(land.height) / single_int(1000000);
    if (!scenario.landmasses.empty()) {
        int wanted = static_cast<int>(truncated(land_km2 * single_int(layout.settlements_per_km2_milli) / single_int(1000) + Single::from_ratio(1, 2)));
        wanted = std::min(layout.max_settlements, std::max(2, wanted));
        mow::sim::Pcg32 rng(seed, 1);
        const Single size_scale = std::min(Single::from_ratio(3, 2), std::max(Single::from_ratio(2, 5), layout.map_scale));
        const Single half = Single::from_ratio(1, 2), edge_percent = single_int(layout.landmass_edge_percent), hundred = single_int(100);
        uint32_t generated = 0;
        for (int attempt = 0; attempt < wanted * 60 && static_cast<int>(generated) < wanted; ++attempt) {
            const ScenarioLandmass& land = scenario.landmasses[rng.bounded(static_cast<uint32_t>(scenario.landmasses.size()))];
            const Single half_x = single(land.width) * half * edge_percent / hundred;
            const Single half_y = single(land.height) * half * edge_percent / hundred;
            // (x is drawn before y; the order of the two draws is part of the layout.)
            const Single offset_x = symmetric(rng, half_x);
            const Single offset_y = symmetric(rng, half_y);
            const Place point{single(land.center_x) + offset_x, single(land.center_y) + offset_y};
            if (!is_land_position(rounded_down(point.x), rounded_down(point.y))) continue;
            const PlanarPoint at = point.at();
            bool blocked = false;
            for (const PlanarPoint& avoid : anchors) blocked = blocked || nearer_than(at, avoid, layout.settlement_keep_clear_m);
            for (const PlanarPoint& avoid : corridor) blocked = blocked || nearer_than(at, avoid, layout.settlement_keep_clear_m);
            for (const Village& other : villages) blocked = blocked || nearer_than(at, other.center.at(), layout.settlement_spacing_m);
            if (blocked) continue;
            Village village;
            village.center = point;
            village.spread_x = between(rng, layout.spread_min_x, layout.spread_max_x) * size_scale;
            village.spread_y = between(rng, layout.spread_min_y, layout.spread_max_y) * size_scale;
            village.count = layout.count_min + static_cast<int>(rng.bounded(static_cast<uint32_t>(layout.count_max - layout.count_min + 1)));
            village.seed = layout.first_generated_seed + generated;
            villages.push_back(village);
            ++generated;
        }
        world_.layout.villages_generated = generated;
    }

    // 2. Public roads. Points are the villages, then the anchors.
    std::vector<PlanarPoint> nodes;
    for (const Village& village : villages) nodes.push_back(village.center.at());
    nodes.insert(nodes.end(), anchors.begin(), anchors.end());
    struct Edge { Squared squared; size_t a, b; };
    std::vector<Edge> edges;
    {
        std::vector<std::pair<size_t, size_t>> seen;   // (low, high), kept sorted for lookup
        const Squared min_sq = squared_length(layout.road_min_length_m);
        const Squared max_sq = squared_length(layout.road_max_length_m);
        for (size_t index = 0; index < nodes.size(); ++index) {
            std::vector<std::pair<Squared, size_t>> nearest;
            for (size_t other = 0; other < nodes.size(); ++other) {
                if (other != index) nearest.push_back({squared_distance(nodes[index], nodes[other]), other});
            }
            std::sort(nearest.begin(), nearest.end(), [](const auto& l, const auto& r) {  // total-order: distance, then node index
                if (less(l.first, r.first)) return true;
                if (less(r.first, l.first)) return false;
                return l.second < r.second;
            });
            for (size_t rank = 0; rank < nearest.size() && rank < static_cast<size_t>(layout.road_neighbours); ++rank) {
                const Squared squared = nearest[rank].first;
                const size_t other = nearest[rank].second;
                const std::pair<size_t, size_t> key{std::min(index, other), std::max(index, other)};
                const auto at = std::lower_bound(seen.begin(), seen.end(), key);
                if (!less(squared, min_sq) && !less(max_sq, squared) && (at == seen.end() || *at != key)) {
                    seen.insert(at, key);
                    edges.push_back({squared, key.first, key.second});
                }
            }
        }
    }
    std::sort(edges.begin(), edges.end(), [](const Edge& l, const Edge& r) {  // total-order: length, then both ends
        if (less(l.squared, r.squared)) return true;
        if (less(r.squared, l.squared)) return false;
        if (l.a != r.a) return l.a < r.a;
        return l.b < r.b;
    });
    std::vector<size_t> group(nodes.size());
    for (size_t index = 0; index < group.size(); ++index) group[index] = index;
    const auto root_of = [&group](size_t node) { while (group[node] != node) node = group[node]; return node; };
    std::vector<PlanarPoint> road_points;
    const auto build_road = [&](const Edge& edge) {
        const PlanarPoint from = nodes[edge.a], to = nodes[edge.b];
        if (!add_public_road(from.x, from.y, to.x, to.y)) return false;
        ++world_.layout.roads_built;
        const int steps = pieces_for(from, to, 60);
        for (int step = 0; step <= steps; ++step) road_points.push_back(between_ends(from, to, step, steps));
        return true;
    };
    std::vector<Edge> leftover;
    for (const Edge& edge : edges) {
        const size_t first = root_of(edge.a), second = root_of(edge.b);
        if (first == second) {
            leftover.push_back(edge);
            continue;
        }
        if (build_road(edge)) group[first] = second;
    }
    mow::sim::Pcg32 road_rng(seed, 2);
    for (const Edge& edge : leftover) {
        if (static_cast<int>(road_rng.bounded(100)) < layout.road_extra_share_percent) build_road(edge);
    }

    // 3. Power feeders, nearest first, like Prim's algorithm from the grid's own nodes. Each
    // village joins by exactly one line, so a feeder opens no new route between existing nodes.
    if (!world_.power_grid.nodes().empty()) {
        struct Joined { uint32_t id; PlanarPoint at; bool station; };
        std::vector<Joined> joined;
        for (const auto& [id, node] : world_.power_grid.nodes()) {
            joined.push_back({id, {node.x, node.y}, node.kind == PowerNodeKind::STATION});
        }
        std::vector<size_t> remaining(villages.size());
        for (size_t index = 0; index < remaining.size(); ++index) remaining[index] = index;
        uint32_t next_id = layout.feeder_first_id;
        const Single reach_scale = std::min(single_int(2), std::max(Single::from_ratio(1, 2), layout.map_scale));
        const Fixed reach = (single(layout.feeder_max_length_m) + single_int(4000) * reach_scale).to_fixed();
        const Squared shortest_allowed = squared_length(layout.feeder_min_length_m);
        while (!remaining.empty() && next_id < 60000) {
            Squared shortest = squared_length(reach);
            size_t pick = remaining.size(), join = joined.size();
            for (size_t r = 0; r < remaining.size(); ++r) {
                const PlanarPoint village = villages[remaining[r]].center.at();
                for (size_t j = 0; j < joined.size(); ++j) {
                    const Squared squared = squared_distance(village, joined[j].at);
                    if (less(squared, shortest) && !less(squared, shortest_allowed)) {
                        shortest = squared;
                        pick = r;
                        join = j;
                    }
                }
            }
            if (pick == remaining.size()) break;
            const PlanarPoint at = villages[remaining[pick]].center.at();
            PowerNode node;
            node.id = next_id;
            node.kind = PowerNodeKind::JUNCTION;
            node.x = at.x;
            node.y = at.y;
            node.owner = -1;
            if (!world_.power_grid.add_node(node)) break;
            // Steel leaves a station or crosses water, as the scenario's own lines do.
            bool steel = joined[join].station;
            const int steps = pieces_for(at, joined[join].at, 30);
            for (int step = 0; step <= steps && !steel; ++step) {
                const PlanarPoint sample = between_ends(joined[join].at, at, step, steps);
                steel = world_.terrain.height_at(sample.x, sample.y) < Fixed::zero();
            }
            if (!world_.power_grid.add_line(next_id, joined[join].id, next_id, steel ? PowerLineKind::STEEL : PowerLineKind::WOOD, -1, {})) break;
            ++world_.layout.feeders_built;
            world_.layout.feeder_ids.push_back(next_id);
            joined.push_back({next_id, at, false});
            remaining.erase(remaining.begin() + static_cast<std::ptrdiff_t>(pick));
            ++next_id;
        }
    }

    // 4. Buildings, village by village, each with its own stream.
    std::vector<uint8_t> cycle;   // the types, repeated by weight
    for (size_t type = 0; type < layout.building_types.size(); ++type) {
        for (int w = 0; w < std::max(1, layout.building_types[type].weight); ++w) cycle.push_back(static_cast<uint8_t>(type));
    }
    if (cycle.empty()) return;
    // The ground's height as the footprint test has always compared it, at single precision.
    const auto height_under = [this](PlanarPoint at) { return transport::single_rounded(world_.terrain.height_at(at.x, at.y)); };
    for (const Village& village : villages) {
        mow::sim::Pcg32 rng(layout.seed + village.seed, 3);
        int placed = 0;
        const int attempts = village.count * layout.attempts_per_building;
        for (int attempt = 0; attempt < attempts && placed < village.count; ++attempt) {
            const Single offset_x = symmetric(rng, village.spread_x);
            const Single offset_y = symmetric(rng, village.spread_y);
            const Place candidate{village.center.x + offset_x, village.center.y + offset_y};
            if (!is_land_position(rounded_down(candidate.x), rounded_down(candidate.y))) continue;
            const PlanarPoint place = candidate.at();
            const uint8_t type = cycle[(static_cast<size_t>(placed) + village.seed) % cycle.size()];
            const LayoutBuildingType& kind = layout.building_types[type];
            // Scenery still needs ground under its whole footprint.
            Fixed low = height_under(place), high = low;
            const Single half = Single::from_ratio(1, 2);
            const Single half_x = single(kind.size_x) * half, half_z = single(kind.size_z) * half;
            const std::array<Place, 4> sides{{{candidate.x - half_x, candidate.y}, {candidate.x + half_x, candidate.y},
                                              {candidate.x, candidate.y - half_z}, {candidate.x, candidate.y + half_z}}};
            for (const Place& side : sides) {
                const Fixed height = height_under(side.at());
                low = mow::sim::min(low, height);
                high = mow::sim::max(high, height);
            }
            if (high - low > layout.support_height_limit_m) continue;
            bool too_close = false;
            for (const PlanarPoint& avoid : anchors) too_close = too_close || nearer_than(place, avoid, layout.building_keep_clear_m);
            for (const PlanarPoint& avoid : corridor) too_close = too_close || nearer_than(place, avoid, layout.corridor_keep_clear_m);
            for (const PlanarPoint& avoid : road_points) too_close = too_close || nearer_than(place, avoid, layout.road_clearance_m);
            if (too_close) continue;
            GeneratedBuilding building;
            building.x = place.x;
            building.y = place.y;
            building.type = type;
            building.scale_permille = static_cast<uint16_t>(layout.scale_min_permille +
                static_cast<int>(rng.bounded(static_cast<uint32_t>(layout.scale_max_permille - layout.scale_min_permille + 1))));
            building.yaw_turns = static_cast<uint16_t>(rng.bounded(65536));
            world_.layout.buildings.push_back(building);
            const Single radius = single(mow::sim::max(kind.size_x, kind.size_z)) * single_int(layout.block_radius_permille) / single_int(1000);
            block_civilian_area(rounded_down(candidate.x), rounded_down(candidate.y), rounded_up(radius));
            ++placed;
        }
    }
}

} // namespace rts
