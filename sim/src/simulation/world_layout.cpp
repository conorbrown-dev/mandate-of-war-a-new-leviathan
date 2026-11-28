// The starting world's layout: villages, public roads, village power feeders and the
// civilian buildings that stand on the ground (and block it). This used to be generated in
// GDScript with Godot's random number generator and pushed in through live calls, so two
// machines could start different worlds. It is now one function of the scenario and the
// layout data, using the project's PCG32 and whole-number draws.
//
// Streams (each is PCG32 seeded from layout.seed + map size, with its own stream number):
//   1 villages, 2 the extra roads, 3 each cluster's buildings (seeded with its own number too).
// Steps, in this order: villages, roads, feeders, buildings.
#include <algorithm>
#include <array>
#include <limits>
#include <vector>

#include "mow/sim/rng.hpp"
#include "simulation/simulation.hpp"

namespace rts {

namespace {

struct Point {
    Coord x = 0, y = 0;
};

Coord clamp_scale(Coord scale, Coord low, Coord high) { return std::min(high, std::max(low, scale)); }

Coord squared_distance(Point a, Point b) {
    const Coord dx = a.x - b.x, dy = a.y - b.y;
    return dx * dx + dy * dy;
}

bool nearer_than(Point a, Point b, Coord distance) { return squared_distance(a, b) < distance * distance; }

// How many pieces of at most `piece` metres make up a run whose squared length is given.
int pieces_for(Coord squared_length, Coord piece) {
    int pieces = 1;
    while (static_cast<Coord>(pieces) * piece * (static_cast<Coord>(pieces) * piece) < squared_length) ++pieces;
    return pieces;
}

// A uniform value in [-extent, extent] metres, in tenths of a metre.
Coord symmetric(mow::sim::Pcg32& rng, Coord extent) {
    const int tenths = static_cast<int>(extent * 10);
    return static_cast<Coord>(static_cast<int>(rng.bounded(static_cast<uint32_t>(2 * tenths + 1))) - tenths) / 10;
}

// A uniform value in [low, high] metres, in tenths of a metre.
Coord between(mow::sim::Pcg32& rng, Coord low, Coord high) {
    const int low_tenths = static_cast<int>(low * 10), high_tenths = static_cast<int>(high * 10);
    return static_cast<Coord>(low_tenths + static_cast<int>(rng.bounded(static_cast<uint32_t>(high_tenths - low_tenths + 1)))) / 10;
}

struct Village {
    Point center;
    Coord spread_x = 0, spread_y = 0;
    int count = 0;
    uint32_t seed = 1;
};

}  // namespace

void Simulation::generate_layout(const ScenarioDefinition& scenario) {
    const LayoutDefinition& layout = scenario.layout;
    layout_ = LayoutState{};
    const uint64_t seed = layout.seed + static_cast<uint64_t>(layout.map_size_km);

    // Points the layout keeps clear of, in a fixed order: the spawns, the Materials sites and
    // fuel depots, the port quays and the power nodes. The roads link them too.
    std::vector<Point> anchors;
    for (const ScenarioSide& side : scenario.sides) anchors.push_back({side.spawn_x, side.spawn_y});
    for (const ScenarioSite::Kind kind : {ScenarioSite::Kind::MATERIALS, ScenarioSite::Kind::FUEL_DEPOT}) {
        for (const ScenarioSite& site : scenario.sites) {
            if (site.kind == kind) anchors.push_back({site.x, site.y});
        }
    }
    for (const ScenarioPort& port : scenario.ports) anchors.push_back({port.quay_x, port.quay_y});
    for (const ScenarioPowerNode& node : scenario.power_nodes) anchors.push_back({node.x, node.y});

    // Transport routes, sampled every 100 m: a blocked cell would make a route invalid.
    std::vector<Point> corridor;
    for (const ScenarioRoute& route : scenario.routes) {
        const Point entry{route.entry_x, route.entry_y}, terminal{route.terminal_x, route.terminal_y};
        const int steps = pieces_for(squared_distance(entry, terminal), 100);
        for (int step = 0; step <= steps; ++step) {
            const Coord along = static_cast<Coord>(step) / static_cast<Coord>(steps);
            corridor.push_back({entry.x + (terminal.x - entry.x) * along, entry.y + (terminal.y - entry.y) * along});
        }
    }

    // 1. Villages: the authored towns, then generated ones on land, apart from everything.
    std::vector<Village> villages;
    for (const LayoutCluster& cluster : layout.clusters) {
        villages.push_back({{cluster.center_x, cluster.center_y}, cluster.spread_x, cluster.spread_y, cluster.count, cluster.seed});
    }
    Coord land_km2 = 0;
    for (const ScenarioLandmass& land : scenario.landmasses) land_km2 += land.width * land.height / 1000000.0f;
    if (!scenario.landmasses.empty()) {
        int wanted = static_cast<int>(land_km2 * static_cast<Coord>(layout.settlements_per_km2_milli) / 1000.0f + 0.5f);
        wanted = std::min(layout.max_settlements, std::max(2, wanted));
        mow::sim::Pcg32 rng(seed, 1);
        const Coord size_scale = clamp_scale(layout.map_scale, 0.4f, 1.5f);
        uint32_t generated = 0;
        for (int attempt = 0; attempt < wanted * 60 && static_cast<int>(generated) < wanted; ++attempt) {
            const ScenarioLandmass& land = scenario.landmasses[rng.bounded(static_cast<uint32_t>(scenario.landmasses.size()))];
            const Coord half_x = land.width * 0.5f * static_cast<Coord>(layout.landmass_edge_percent) / 100.0f;
            const Coord half_y = land.height * 0.5f * static_cast<Coord>(layout.landmass_edge_percent) / 100.0f;
            const Point point{land.center_x + symmetric(rng, half_x), land.center_y + symmetric(rng, half_y)};
            if (!is_land_position(point.x, point.y)) continue;
            bool blocked = false;
            for (const Point& avoid : anchors) blocked = blocked || nearer_than(point, avoid, layout.settlement_keep_clear_m);
            for (const Point& avoid : corridor) blocked = blocked || nearer_than(point, avoid, layout.settlement_keep_clear_m);
            for (const Village& other : villages) blocked = blocked || nearer_than(point, other.center, layout.settlement_spacing_m);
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
        layout_.villages_generated = generated;
    }

    // 2. Public roads. Points are the villages, then the anchors.
    std::vector<Point> nodes;
    for (const Village& village : villages) nodes.push_back(village.center);
    nodes.insert(nodes.end(), anchors.begin(), anchors.end());
    struct Edge { Coord squared; size_t a, b; };
    std::vector<Edge> edges;
    {
        std::vector<std::pair<size_t, size_t>> seen;   // (low, high), kept sorted for lookup
        const Coord min_sq = layout.road_min_length_m * layout.road_min_length_m;
        const Coord max_sq = layout.road_max_length_m * layout.road_max_length_m;
        for (size_t index = 0; index < nodes.size(); ++index) {
            std::vector<std::pair<Coord, size_t>> nearest;
            for (size_t other = 0; other < nodes.size(); ++other) {
                if (other != index) nearest.push_back({squared_distance(nodes[index], nodes[other]), other});
            }
            std::sort(nearest.begin(), nearest.end());  // total-order: distance, then node index
            for (size_t rank = 0; rank < nearest.size() && rank < static_cast<size_t>(layout.road_neighbours); ++rank) {
                const Coord squared = nearest[rank].first;
                const size_t other = nearest[rank].second;
                const std::pair<size_t, size_t> key{std::min(index, other), std::max(index, other)};
                const auto at = std::lower_bound(seen.begin(), seen.end(), key);
                if (squared >= min_sq && squared <= max_sq && (at == seen.end() || *at != key)) {
                    seen.insert(at, key);
                    edges.push_back({squared, key.first, key.second});
                }
            }
        }
    }
    std::sort(edges.begin(), edges.end(), [](const Edge& l, const Edge& r) {  // total-order: length, then both ends
        if (l.squared != r.squared) return l.squared < r.squared;
        if (l.a != r.a) return l.a < r.a;
        return l.b < r.b;
    });
    std::vector<size_t> group(nodes.size());
    for (size_t index = 0; index < group.size(); ++index) group[index] = index;
    const auto root_of = [&group](size_t node) { while (group[node] != node) node = group[node]; return node; };
    std::vector<Point> road_points;
    const auto build_road = [&](const Edge& edge) {
        const Point from = nodes[edge.a], to = nodes[edge.b];
        if (!is_finite(from.x) || !is_finite(from.y) || !is_finite(to.x) || !is_finite(to.y) ||
            !add_public_road(to_fixed(from.x), to_fixed(from.y), to_fixed(to.x), to_fixed(to.y))) return false;
        ++layout_.roads_built;
        const int steps = pieces_for(edge.squared, 60);
        for (int step = 0; step <= steps; ++step) {
            const Coord along = static_cast<Coord>(step) / static_cast<Coord>(steps);
            road_points.push_back({from.x + (to.x - from.x) * along, from.y + (to.y - from.y) * along});
        }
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
    if (!power_grid_.nodes().empty()) {
        struct Joined { uint32_t id; Point at; bool station; };
        std::vector<Joined> joined;
        for (const auto& [id, node] : power_grid_.nodes()) {
            joined.push_back({id, {to_coord(node.x), to_coord(node.y)}, node.kind == PowerNodeKind::STATION});
        }
        std::vector<size_t> remaining(villages.size());
        for (size_t index = 0; index < remaining.size(); ++index) remaining[index] = index;
        uint32_t next_id = layout.feeder_first_id;
        const Coord reach = layout.feeder_max_length_m + 4000.0f * clamp_scale(layout.map_scale, 0.5f, 2.0f);
        while (!remaining.empty() && next_id < 60000) {
            Coord shortest = reach * reach;
            size_t pick = remaining.size(), join = joined.size();
            for (size_t r = 0; r < remaining.size(); ++r) {
                const Point village = villages[remaining[r]].center;
                for (size_t j = 0; j < joined.size(); ++j) {
                    const Coord squared = squared_distance(village, joined[j].at);
                    if (squared < shortest && squared >= layout.feeder_min_length_m * layout.feeder_min_length_m) {
                        shortest = squared;
                        pick = r;
                        join = j;
                    }
                }
            }
            if (pick == remaining.size()) break;
            const Point at = villages[remaining[pick]].center;
            PowerNode node;
            node.id = next_id;
            node.kind = PowerNodeKind::JUNCTION;
            node.x = to_fixed(at.x);
            node.y = to_fixed(at.y);
            node.owner = -1;
            if (!power_grid_.add_node(node)) break;
            // Steel leaves a station or crosses water, as the scenario's own lines do.
            bool steel = joined[join].station;
            const int steps = pieces_for(shortest, 30);
            for (int step = 0; step <= steps && !steel; ++step) {
                const Coord along = std::min(1.0f, static_cast<Coord>(step) / static_cast<Coord>(steps));
                const Coord px = joined[join].at.x + (at.x - joined[join].at.x) * along;
                const Coord py = joined[join].at.y + (at.y - joined[join].at.y) * along;
                steel = terrain_.height_at(to_fixed(px), to_fixed(py)) < Fixed::zero();
            }
            if (!power_grid_.add_line(next_id, joined[join].id, next_id, steel ? PowerLineKind::STEEL : PowerLineKind::WOOD, -1, {})) break;
            ++layout_.feeders_built;
            layout_.feeder_ids.push_back(next_id);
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
    for (const Village& village : villages) {
        mow::sim::Pcg32 rng(layout.seed + village.seed, 3);
        int placed = 0;
        const int attempts = village.count * layout.attempts_per_building;
        for (int attempt = 0; attempt < attempts && placed < village.count; ++attempt) {
            const Point candidate{village.center.x + symmetric(rng, village.spread_x), village.center.y + symmetric(rng, village.spread_y)};
            if (!is_land_position(candidate.x, candidate.y)) continue;
            const uint8_t type = cycle[(static_cast<size_t>(placed) + village.seed) % cycle.size()];
            const LayoutBuildingType& kind = layout.building_types[type];
            // Scenery still needs ground under its whole footprint.
            Coord low = to_coord(terrain_.height_at(to_fixed(candidate.x), to_fixed(candidate.y))), high = low;
            const std::array<Point, 4> sides{{{-kind.size_x * 0.5f, 0.0f}, {kind.size_x * 0.5f, 0.0f}, {0.0f, -kind.size_z * 0.5f}, {0.0f, kind.size_z * 0.5f}}};
            for (const Point& offset : sides) {
                const Coord height = to_coord(terrain_.height_at(to_fixed(candidate.x + offset.x),
                                                                 to_fixed(candidate.y + offset.y)));
                low = std::min(low, height);
                high = std::max(high, height);
            }
            if (high - low > layout.support_height_limit_m) continue;
            bool too_close = false;
            for (const Point& avoid : anchors) too_close = too_close || nearer_than(candidate, avoid, layout.building_keep_clear_m);
            for (const Point& avoid : corridor) too_close = too_close || nearer_than(candidate, avoid, layout.corridor_keep_clear_m);
            for (const Point& avoid : road_points) too_close = too_close || nearer_than(candidate, avoid, layout.road_clearance_m);
            if (too_close) continue;
            GeneratedBuilding building;
            building.x = candidate.x;
            building.y = candidate.y;
            building.type = type;
            building.scale_permille = static_cast<uint16_t>(layout.scale_min_permille +
                static_cast<int>(rng.bounded(static_cast<uint32_t>(layout.scale_max_permille - layout.scale_min_permille + 1))));
            building.yaw_turns = static_cast<uint16_t>(rng.bounded(65536));
            layout_.buildings.push_back(building);
            block_civilian_area(candidate.x, candidate.y,
                                std::max(kind.size_x, kind.size_z) * static_cast<Coord>(layout.block_radius_permille) / 1000.0f);
            ++placed;
        }
    }
}

} // namespace rts
