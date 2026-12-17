// The starting world's layout: villages, public roads, village power feeders and the
// civilian buildings that stand on the ground (and block it). This used to be generated in
// GDScript with Godot's random number generator and pushed in through live calls, so two
// machines could start different worlds. It is now one function of the scenario and the
// layout data, using the project's PCG32 and whole-number draws.
//
// Streams (each is PCG32 seeded from layout.seed + map size, with its own stream number):
//   1 villages, 2 the curve of each road, 3 each village's buildings (seeded with its own number too).
// Steps, in this order: villages, which places a road joins, village plans, roads, streets,
// feeders, buildings.
//
// Roads and village plans are worked out in Fixed. Villages themselves are still drawn as the
// single-precision arithmetic did (legacy::Single): a village's spread is cut to whole tenths of a
// metre and decides what is drawn next from the stream, so changing it would move every village.
#include <algorithm>
#include <array>
#include <vector>

#include "mow/sim/rng.hpp"
#include "mow/sim/trig.hpp"
#include "simulation/legacy_single.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/road_network.hpp"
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

// A unit vector from `from` toward `to`; along x when the two are one place.
PlanarPoint direction(PlanarPoint from, PlanarPoint to) {
    const Fixed dx = to.x - from.x, dy = to.y - from.y;
    const Fixed length = motion::length(dx, dy);
    if (length <= Fixed::zero()) return {Fixed::one(), Fixed::zero()};
    return {dx / length, dy / length};
}

// A village's streets. u runs along the main street and v across it. Rows are streets parallel
// to the main one (row 0), at these offsets along v; a village with back streets has a cross
// street along v through the centre that joins them.
struct Plan {
    PlanarPoint center, u{Fixed::one(), Fixed::zero()};
    Fixed half_length;
    std::vector<Fixed> rows;     // in the order buildings fill them: 0, +d, -d, +2d, ...
    Fixed low, high;             // the cross street's ends along v: the outermost rows

    PlanarPoint v() const { return {-u.y, u.x}; }
    PlanarPoint at(Fixed along_u, Fixed along_v) const {
        return {center.x + u.x * along_u - u.y * along_v, center.y + u.y * along_u + u.x * along_v};
    }
    // Where a road from `other` comes in: the nearest end of a street.
    PlanarPoint gateway(PlanarPoint other) const {
        PlanarPoint best = at(half_length, Fixed::zero());
        const auto consider = [&best, other](PlanarPoint end) {
            if (less(squared_distance(end, other), squared_distance(best, other))) best = end;
        };
        consider(at(-half_length, Fixed::zero()));
        if (high != Fixed::zero()) consider(at(Fixed::zero(), high));
        if (low != Fixed::zero()) consider(at(Fixed::zero(), low));
        return best;
    }
};

struct RoadPiece {
    PlanarPoint from, to;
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

    // 2. Which places a road joins: the transport road (already a road, drawn by the
    // presentation), the villages, then the other places of note. A place close to an earlier
    // one is served by its road end.
    std::vector<PlanarPoint> nodes;
    for (const ScenarioRoute& route : scenario.routes) {
        if (route.mode != 1) continue;   // rail
        nodes.push_back({route.entry_x, route.entry_y});
        nodes.push_back({route.terminal_x, route.terminal_y});
    }
    const size_t corridor_ends = nodes.size();
    const size_t first_village = nodes.size();
    for (const Village& village : villages) nodes.push_back(village.center.at());
    {
        std::vector<PlanarPoint> places;
        for (const ScenarioSide& side : scenario.sides) places.push_back({side.spawn_x, side.spawn_y});
        for (const ScenarioSite& site : scenario.sites) places.push_back({site.x, site.y});
        for (const ScenarioPort& port : scenario.ports) places.push_back({port.quay_x, port.quay_y});
        for (const ScenarioPowerNode& node : scenario.power_nodes) {
            if (node.kind == 0) places.push_back({node.x, node.y});
        }
        for (const PlanarPoint& place : places) {
            bool served = false;
            for (const PlanarPoint& node : nodes) served = served || nearer_than(place, node, layout.road_merge_m);
            if (!served) nodes.push_back(place);
        }
    }
    const auto is_village = [&](size_t node) { return node >= first_village && node < first_village + villages.size(); };

    struct Link { size_t to; Fixed length; PlanarPoint heading; };
    std::vector<std::vector<Link>> links(nodes.size());
    const auto connect = [&nodes, &links](size_t a, size_t b) {
        const Fixed length = motion::length(nodes[b].x - nodes[a].x, nodes[b].y - nodes[a].y);
        links[a].push_back({b, length, direction(nodes[a], nodes[b])});
        links[b].push_back({a, length, direction(nodes[b], nodes[a])});
    };
    for (size_t end = 0; end + 1 < corridor_ends; end += 2) connect(end, end + 1);

    const auto on_land = [this](PlanarPoint from, PlanarPoint to) {
        const int steps = pieces_for(from, to, 50);
        for (int step = 0; step <= steps; ++step) {
            const PlanarPoint at = between_ends(from, to, step, steps);
            if (!is_land_position(at.x, at.y)) return false;
        }
        return true;
    };
    // Is there a way from a to b over the links so far that is no longer than `limit`?
    const auto reachable_within = [&links](size_t a, size_t b, Fixed limit) {
        std::vector<Fixed> best(links.size(), limit + Fixed::one());
        std::vector<uint8_t> done(links.size(), 0);
        best[a] = Fixed::zero();
        for (;;) {
            size_t next = links.size();
            for (size_t i = 0; i < links.size(); ++i) {
                if (!done[i] && best[i] <= limit && (next == links.size() || best[i] < best[next])) next = i;
            }
            if (next == links.size()) return false;
            if (next == b) return true;
            done[next] = 1;
            for (const Link& link : links[next]) best[link.to] = mow::sim::min(best[link.to], best[next] + link.length);
        }
    };
    struct Edge { Squared squared; size_t a, b; };
    std::vector<Edge> edges;
    {
        const Squared min_sq = squared_length(layout.road_min_length_m);
        const Squared max_sq = squared_length(layout.road_max_length_m);
        for (size_t a = 0; a < nodes.size(); ++a) {
            for (size_t b = a + 1; b < nodes.size(); ++b) {
                const Squared squared = squared_distance(nodes[a], nodes[b]);
                if (!less(squared, min_sq) && !less(max_sq, squared)) edges.push_back({squared, a, b});
            }
        }
    }
    std::sort(edges.begin(), edges.end(), [](const Edge& l, const Edge& r) {  // total-order: length, then both ends
        if (less(l.squared, r.squared)) return true;
        if (less(r.squared, l.squared)) return false;
        if (l.a != r.a) return l.a < r.a;
        return l.b < r.b;
    });
    const Fixed cos_limit = mow::sim::cos(mow::sim::Angle::from_turn_fraction(static_cast<uint32_t>(layout.road_min_angle_deg), 360));
    // Is there already a road leaving `node` in nearly this direction?
    const auto crowded = [&links, cos_limit](size_t node, PlanarPoint heading) {
        for (const Link& link : links[node]) {
            if (link.heading.x * heading.x + link.heading.y * heading.y > cos_limit) return true;
        }
        return false;
    };
    const Fixed any_length = Fixed::from_int(1000000);
    std::vector<std::pair<size_t, size_t>> chosen;
    for (const Edge& edge : edges) {
        const PlanarPoint from = nodes[edge.a], to = nodes[edge.b];
        const Fixed length = motion::length(to.x - from.x, to.y - from.y);
        if (reachable_within(edge.a, edge.b, length * Fixed::from_ratio(layout.road_stretch_permille, 1000))) continue;
        // A road that only shortens a journey must not run beside another; one that joins places may.
        if ((crowded(edge.a, direction(from, to)) || crowded(edge.b, direction(to, from))) &&
            reachable_within(edge.a, edge.b, any_length)) continue;
        if (!on_land(from, to)) continue;
        connect(edge.a, edge.b);
        chosen.push_back({edge.a, edge.b});
    }

    // 3. Village plans. The main street points along the village's shortest road.
    std::vector<Plan> plans(villages.size());
    for (size_t index = 0; index < villages.size(); ++index) {
        const Village& village = villages[index];
        Plan& plan = plans[index];
        plan.center = village.center.at();
        const std::vector<Link>& out = links[first_village + index];
        for (size_t i = 0, best = 0; i < out.size(); ++i) {
            if (i == 0 || out[i].length < out[best].length) {
                best = i;
                plan.u = out[i].heading;
            }
        }
        const Fixed spread = mow::sim::max(village.spread_x.to_fixed(), village.spread_y.to_fixed());
        plan.half_length = mow::sim::max(Fixed::from_int(150), mow::sim::min(spread, Fixed::from_int(village.count * 20)));
        // With gaps and lost lots a building takes about 22 m of half a street (which has four
        // frontages, two sides of each half), so only a village too tight for its count gets back
        // streets.
        const int per_row = std::max(4, static_cast<int>(plan.half_length.raw() / Fixed::kOneRaw / 22));
        const int row_count = std::min(5, std::max(1, (village.count + per_row - 1) / per_row));
        for (int row = 0; row < row_count; ++row) {
            const int step = (row + 1) / 2 * (row % 2 == 1 ? 1 : -1);
            const Fixed offset = layout.block_depth_m * Fixed::from_int(step);
            plan.rows.push_back(offset);
            plan.low = mow::sim::min(plan.low, offset);
            plan.high = mow::sim::max(plan.high, offset);
        }
    }

    // 4. Roads between places, each with a gentle curve, then the village streets.
    std::vector<RoadPiece> pieces;
    const auto lay = [&](PlanarPoint from, PlanarPoint to) {
        if (!add_public_road(from.x, from.y, to.x, to.y)) return false;
        ++world_.layout.roads_built;
        pieces.push_back({from, to});
        return true;
    };
    mow::sim::Pcg32 road_rng(seed, 2);
    std::vector<std::vector<PlanarPoint>> arrivals(plans.size());   // the street ends a road comes in at
    const auto way_in = [&](size_t node, size_t other) {
        if (!is_village(node)) return nodes[node];
        const size_t village = node - first_village;
        arrivals[village].push_back(plans[village].gateway(nodes[other]));
        return arrivals[village].back();
    };
    for (const auto& [a, b] : chosen) {
        const PlanarPoint from = way_in(a, b);
        const PlanarPoint to = way_in(b, a);
        const Fixed length = motion::length(to.x - from.x, to.y - from.y);
        const PlanarPoint heading = direction(from, to);
        const int swing = static_cast<int>(road_rng.bounded(2001)) - 1000;
        Fixed bow = mow::sim::min(length * Fixed::from_ratio(layout.road_bow_permille, 1000), layout.road_bow_max_m) *
                    Fixed::from_ratio(swing, 1000);
        const int steps = std::max(1, static_cast<int>(length.raw() / Fixed::kOneRaw / 220));
        std::vector<PlanarPoint> path;
        // The curve if it stays on land, else the straight line.
        for (int attempt = 0; attempt < 2; ++attempt) {
            path.clear();
            for (int step = 0; step <= steps; ++step) {
                PlanarPoint at = between_ends(from, to, step, steps);
                const Fixed sway = bow * Fixed::from_ratio(4 * step * (steps - step), steps * steps);
                at.x = at.x - heading.y * sway;
                at.y = at.y + heading.x * sway;
                path.push_back(at);
            }
            bool dry = true;
            for (size_t i = 0; i + 1 < path.size(); ++i) dry = dry && on_land(path[i], path[i + 1]);
            if (dry) break;
            bow = Fixed::zero();
        }
        for (size_t i = 0; i + 1 < path.size(); ++i) lay(path[i], path[i + 1]);
    }
    // The streets are only planned here: buildings keep off them, and afterwards each is laid
    // as far as the buildings on it or the road coming in reach.
    std::vector<std::vector<std::array<bool, 2>>> open(plans.size());   // per village and row: the -u and +u halves
    for (size_t index = 0; index < plans.size(); ++index) {
        const Plan& plan = plans[index];
        const Fixed zero = Fixed::zero();
        const auto plot = [&](PlanarPoint from, PlanarPoint to) {
            if (!on_land(from, to)) return false;
            pieces.push_back({from, to});
            return true;
        };
        std::vector<Fixed> crossings = plan.rows;
        std::sort(crossings.begin(), crossings.end());  // total-order: the offsets are all different
        for (size_t i = 0; i + 1 < crossings.size(); ++i) plot(plan.at(zero, crossings[i]), plan.at(zero, crossings[i + 1]));
        for (const Fixed row : plan.rows) {
            const bool back = plot(plan.at(-plan.half_length, row), plan.at(zero, row));
            const bool ahead = plot(plan.at(zero, row), plan.at(plan.half_length, row));
            open[index].push_back({back, ahead});
        }
    }

    // 5. Power feeders, nearest first, like Prim's algorithm from the grid's own nodes. Each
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

    // 6. Buildings, village by village, each with its own stream: rows facing the streets,
    // filled from the centre outwards with the centre's kinds first.
    std::vector<uint8_t> cycle;   // the types, repeated by weight
    for (size_t type = 0; type < layout.building_types.size(); ++type) {
        for (int w = 0; w < std::max(1, layout.building_types[type].weight); ++w) cycle.push_back(static_cast<uint8_t>(type));
    }
    if (cycle.empty()) return;
    // The ground's height as the footprint test has always compared it, at single precision.
    const auto height_under = [this](PlanarPoint at) { return transport::single_rounded(world_.terrain.height_at(at.x, at.y)); };
    const Fixed half = Fixed::from_ratio(1, 2);
    const Fixed road_half = get_road_settings().width * half;
    const Fixed road_reach = road_half + layout.road_clearance_m;
    // The ground is closed only when every building stands: a closed navigation cell is far wider
    // than a lot and would read as water to the lots beside it.
    std::vector<std::pair<PlanarPoint, Fixed>> closed;
    for (size_t index = 0; index < villages.size(); ++index) {
        const Village& village = villages[index];
        const Plan& plan = plans[index];
        mow::sim::Pcg32 rng(layout.seed + village.seed, 3);

        std::vector<uint8_t> wanted;
        std::vector<int> used(layout.building_types.size(), 0);
        for (size_t draw = 0; static_cast<int>(wanted.size()) < village.count && draw < cycle.size() * 4; ++draw) {
            const uint8_t type = cycle[(draw + village.seed) % cycle.size()];
            const LayoutBuildingType& kind = layout.building_types[type];
            if (village.count < kind.min_village_count) continue;
            if (kind.max_per_village > 0 && used[type] >= kind.max_per_village) continue;
            ++used[type];
            wanted.push_back(type);
        }
        std::stable_sort(wanted.begin(), wanted.end(), [&layout](uint8_t l, uint8_t r) {
            return layout.building_types[l].zone < layout.building_types[r].zone;
        });

        // Frontages: each side of each half of each street, with how far out it is filled.
        struct Frontage { size_t row; int half, side; Fixed reached; };
        std::vector<Frontage> frontages;
        for (size_t row = 0; row < plan.rows.size(); ++row) {
            for (const int way : {1, -1}) {
                if (!open[index][row][way > 0 ? 1 : 0]) continue;
                for (const int side : {1, -1}) frontages.push_back({row, way, side, road_reach});
            }
        }
        // How far along each half street the buildings reach.
        std::vector<std::array<Fixed, 2>> built_to(plan.rows.size());
        size_t next = 0;
        while (next < wanted.size()) {
            // The frontage whose next place is nearest the centre of the village.
            size_t pick = frontages.size();
            Fixed nearest = Fixed::zero();
            for (size_t i = 0; i < frontages.size(); ++i) {
                if (frontages[i].reached >= plan.half_length) continue;
                const Fixed away = frontages[i].reached + mow::sim::abs(plan.rows[frontages[i].row]);
                if (pick == frontages.size() || away < nearest) {
                    pick = i;
                    nearest = away;
                }
            }
            if (pick == frontages.size()) break;
            Frontage& frontage = frontages[pick];
            const uint8_t type = wanted[next];
            const LayoutBuildingType& kind = layout.building_types[type];
            const uint16_t scale = static_cast<uint16_t>(layout.scale_min_permille +
                static_cast<int>(rng.bounded(static_cast<uint32_t>(layout.scale_max_permille - layout.scale_min_permille + 1))));
            const Fixed grown = Fixed::from_ratio(scale, 1000);
            // The longer side of the footprint runs along the street.
            const bool turned = kind.size_z > kind.size_x;
            const Fixed wide = (turned ? kind.size_z : kind.size_x) * grown;
            const Fixed deep = (turned ? kind.size_x : kind.size_z) * grown;
            const Fixed wide_half = wide * half, deep_half = deep * half;
            const Fixed along_u = (frontage.reached + wide_half) * Fixed::from_int(frontage.half);
            const Fixed along_v = plan.rows[frontage.row] +
                (road_half + layout.street_setback_m + deep_half) * Fixed::from_int(frontage.side);
            const PlanarPoint place = plan.at(along_u, along_v);

            bool clear = is_land_position(place.x, place.y);
            const std::array<PlanarPoint, 4> corners{{
                plan.at(along_u - wide_half, along_v - deep_half), plan.at(along_u + wide_half, along_v - deep_half),
                plan.at(along_u - wide_half, along_v + deep_half), plan.at(along_u + wide_half, along_v + deep_half)}};
            Fixed low = height_under(place), high = low;
            for (const PlanarPoint& corner : corners) {
                clear = clear && is_land_position(corner.x, corner.y);
                const Fixed height = height_under(corner);
                low = mow::sim::min(low, height);
                high = mow::sim::max(high, height);
            }
            clear = clear && high - low <= layout.support_height_limit_m;
            for (const PlanarPoint& avoid : anchors) clear = clear && !nearer_than(place, avoid, layout.building_keep_clear_m);
            for (const PlanarPoint& avoid : corridor) clear = clear && !nearer_than(place, avoid, layout.corridor_keep_clear_m);
            // No road or street runs through the footprint or the margin round it.
            const Fixed margin_u = wide_half + road_reach, margin_v = deep_half + road_reach;
            for (size_t p = 0; clear && p < pieces.size(); ++p) {
                const RoadPiece& piece = pieces[p];
                const PlanarPoint close = motion::nearest_on_segment(place.x, place.y, piece.from.x, piece.from.y,
                                                                     piece.to.x, piece.to.y);
                if (!nearer_than(place, close, margin_u + margin_v)) continue;
                const int steps = pieces_for(piece.from, piece.to, 8);
                for (int step = 0; clear && step <= steps; ++step) {
                    const PlanarPoint at = between_ends(piece.from, piece.to, step, steps);
                    const Fixed dx = at.x - place.x, dy = at.y - place.y;
                    clear = !(mow::sim::abs(dx * plan.u.x + dy * plan.u.y) < margin_u &&
                              mow::sim::abs(dy * plan.u.x - dx * plan.u.y) < margin_v);
                }
            }
            // Nor does it crowd a building already standing (its own row is spaced by construction).
            const Fixed room = mow::sim::min(wide, deep) * half + layout.building_gap_m;
            for (size_t other = 0; clear && other < world_.layout.buildings.size(); ++other) {
                const GeneratedBuilding& built = world_.layout.buildings[other];
                clear = !nearer_than(place, {built.x, built.y}, room);
            }
            if (!clear) {
                frontage.reached = frontage.reached + Fixed::from_int(20);
                continue;
            }

            // The front (+z of the model) faces the street.
            const PlanarPoint v = plan.v();
            const Fixed toward = Fixed::from_int(-frontage.side);
            mow::sim::Angle yaw = mow::sim::atan2(v.x * toward, v.y * toward);
            if (turned) yaw = yaw + mow::sim::Angle::quarter();
            GeneratedBuilding building;
            building.x = place.x;
            building.y = place.y;
            building.type = type;
            building.scale_permille = scale;
            building.yaw_turns = static_cast<uint16_t>(yaw.turn32 >> 16);
            world_.layout.buildings.push_back(building);
            const Single radius = single(mow::sim::max(kind.size_x, kind.size_z)) * single_int(layout.block_radius_permille) / single_int(1000);
            closed.push_back({place, rounded_up(radius)});
            frontage.reached = frontage.reached + wide + layout.building_gap_m;
            Fixed& used_to = built_to[frontage.row][frontage.half > 0 ? 1 : 0];
            used_to = mow::sim::max(used_to, frontage.reached);
            ++next;
        }

        // The village's streets. A half street runs on to its end if a road comes in there,
        // else just past its last building; a row nobody uses is left out. They are broken
        // where they meet, so that every junction is a shared road end.
        const auto arrives = [&arrivals, index](PlanarPoint end) {
            for (const PlanarPoint& in : arrivals[index]) {
                if (in.x == end.x && in.y == end.y) return true;
            }
            return false;
        };
        Fixed cross_low = Fixed::zero(), cross_high = Fixed::zero();
        if (plan.high != Fixed::zero() && arrives(plan.at(Fixed::zero(), plan.high))) cross_high = plan.high;
        if (plan.low != Fixed::zero() && arrives(plan.at(Fixed::zero(), plan.low))) cross_low = plan.low;
        for (size_t row = 0; row < plan.rows.size(); ++row) {
            const Fixed offset = plan.rows[row];
            for (const int way : {-1, 1}) {
                if (!open[index][row][way > 0 ? 1 : 0]) continue;
                const Fixed sign = Fixed::from_int(way);
                Fixed length = built_to[row][way > 0 ? 1 : 0];
                if (length > Fixed::zero()) {
                    length = mow::sim::min(plan.half_length, mow::sim::max(length, Fixed::from_int(60)));
                }
                if (offset == Fixed::zero() && arrives(plan.at(plan.half_length * sign, offset))) length = plan.half_length;
                if (length <= Fixed::zero()) continue;
                lay(plan.at(Fixed::zero(), offset), plan.at(length * sign, offset));
                cross_low = mow::sim::min(cross_low, offset);
                cross_high = mow::sim::max(cross_high, offset);
            }
        }
        std::vector<Fixed> crossings{Fixed::zero()};
        for (const Fixed row : plan.rows) {
            if (row != Fixed::zero() && row >= cross_low && row <= cross_high) crossings.push_back(row);
        }
        std::sort(crossings.begin(), crossings.end());  // total-order: the offsets are all different
        for (size_t i = 0; i + 1 < crossings.size(); ++i) {
            lay(plan.at(Fixed::zero(), crossings[i]), plan.at(Fixed::zero(), crossings[i + 1]));
        }
    }
    for (const auto& [place, radius] : closed) block_civilian_area(place.x, place.y, radius);
}

} // namespace rts
