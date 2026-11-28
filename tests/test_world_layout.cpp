#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

#include "content/file_host_io.hpp"
#include "content/scenario_loader.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

ScenarioDefinition load(double scale = 1.0) {
    content::install_file_host_io();
    ScenarioDefinition definition;
    const std::string problem = content::load_scenario("data/scenarios/broken_strait/scenario.json", definition, scale);
    check(problem.empty(), problem.c_str());
    return definition;
}

struct World {
    Simulation simulation;
    explicit World(const ScenarioDefinition& definition) {
        const std::string problem = simulation.build_world(definition);
        check(problem.empty(), problem.c_str());
    }
    World() : World(load()) {}
};

float distance(float ax, float ay, float bx, float by) { return std::hypot(ax - bx, ay - by); }

// Points every 60 m along each road, as the generator samples them.
std::vector<std::pair<float, float>> road_samples(const Simulation& simulation) {
    std::vector<std::pair<float, float>> points;
    for (const auto& road : simulation.road_network().segments()) {
        struct { float start_x, start_y, end_x, end_y; } segment{to_coord(road.start_x), to_coord(road.start_y), to_coord(road.end_x), to_coord(road.end_y)};
        const float length = distance(segment.start_x, segment.start_y, segment.end_x, segment.end_y);
        const int steps = std::max(1, static_cast<int>(std::ceil(length / 60.0f)));
        for (int step = 0; step <= steps; ++step) {
            const float along = static_cast<float>(step) / static_cast<float>(steps);
            points.push_back({segment.start_x + (segment.end_x - segment.start_x) * along,
                              segment.start_y + (segment.end_y - segment.start_y) * along});
        }
    }
    return points;
}
}  // namespace

TEST(the_generated_layout_is_the_same_every_time) {
    World first, second;
    check(first.simulation.layout().buildings.size() > 100, "the layout is not empty");
    check(first.simulation.full_state_hash() == second.simulation.full_state_hash(), "two builds give identical worlds");
    const auto& a = first.simulation.layout().buildings;
    const auto& b = second.simulation.layout().buildings;
    bool same = a.size() == b.size();
    for (size_t i = 0; same && i < a.size(); ++i) same = a[i].x == b[i].x && a[i].y == b[i].y && a[i].type == b[i].type &&
                                                          a[i].scale_permille == b[i].scale_permille && a[i].yaw_turns == b[i].yaw_turns;
    check(same, "and the same buildings in the same order");
}

TEST(a_different_seed_or_map_size_is_a_different_layout) {
    World base;
    ScenarioDefinition other_seed = load();
    other_seed.layout.seed += 1;
    World reseeded(other_seed);
    check(base.simulation.full_state_hash() != reseeded.simulation.full_state_hash(), "another seed gives another layout");
    World smaller(load(0.5));
    check(base.simulation.full_state_hash() != smaller.simulation.full_state_hash(), "another map size gives another layout");
}

TEST(generated_roads_are_real_public_roads_between_nearby_places) {
    World world;
    const auto& segments = world.simulation.road_network().segments();
    check(segments.size() == world.simulation.layout().roads_built && segments.size() >= 30, "the roads exist and are counted");
    for (const auto& segment : segments) {
        check(segment.completed && segment.owner == FactionId::ELITE_PRECISION && segment.engineer == INVALID_ENTITY, "finished scenery that belongs to nobody");
        const float length = distance(to_coord(segment.start_x), to_coord(segment.start_y), to_coord(segment.end_x), to_coord(segment.end_y));
        check(length >= 100.0f && length <= 9000.0f, "each road is between 100 m and 9 km");
    }
    // Places that were linked share a road end, so they form groups; there should be few of them.
    std::vector<std::pair<float, float>> ends;
    std::vector<std::vector<size_t>> links;
    const auto id_of = [&ends, &links](float x, float y) {
        for (size_t i = 0; i < ends.size(); ++i) if (ends[i].first == x && ends[i].second == y) return i;
        ends.push_back({x, y});
        links.emplace_back();
        return ends.size() - 1;
    };
    for (const auto& segment : segments) {
        const size_t a = id_of(to_coord(segment.start_x), to_coord(segment.start_y)), b = id_of(to_coord(segment.end_x), to_coord(segment.end_y));
        links[a].push_back(b);
        links[b].push_back(a);
    }
    std::vector<int> seen(ends.size(), 0);
    int groups = 0;
    for (size_t start = 0; start < ends.size(); ++start) {
        if (seen[start]) continue;
        ++groups;
        std::vector<size_t> stack{start};
        seen[start] = 1;
        while (!stack.empty()) {
            const size_t at = stack.back();
            stack.pop_back();
            for (const size_t next : links[at]) if (!seen[next]) { seen[next] = 1; stack.push_back(next); }
        }
    }
    check(groups <= 4, "the roads join into at most a few networks (the strait splits the land)");
}

TEST(buildings_stand_on_land_and_keep_clear_of_roads_bases_sites_and_routes) {
    World world;
    const ScenarioDefinition definition = load();
    // A building blocks the ground it stands on, so "is this land?" is asked of the same world before the layout.
    ScenarioDefinition bare_definition = definition;
    bare_definition.layout.present = false;
    World bare(bare_definition);
    const auto roads = road_samples(world.simulation);
    for (const GeneratedBuilding& building : world.simulation.layout().buildings) {
        check(bare.simulation.is_land_position(building.x, building.y), "on land");
        check(building.type < definition.layout.building_types.size(), "a known building type");
        check(building.scale_permille >= 820 && building.scale_permille <= 1160, "scale within its range");
        for (const auto& side : definition.sides) check(distance(to_coord(building.x), to_coord(building.y), to_coord(side.spawn_x), to_coord(side.spawn_y)) >= 650.0f, "clear of a base");
        for (const auto& site : definition.sites) check(distance(to_coord(building.x), to_coord(building.y), to_coord(site.x), to_coord(site.y)) >= 650.0f, "clear of a site or depot");
        for (const auto& port : definition.ports) check(distance(to_coord(building.x), to_coord(building.y), to_coord(port.quay_x), to_coord(port.quay_y)) >= 650.0f, "clear of a port");
        for (const auto& node : definition.power_nodes) check(distance(to_coord(building.x), to_coord(building.y), to_coord(node.x), to_coord(node.y)) >= 650.0f, "clear of a power node");
        for (const auto& route : definition.routes) {
            const float length = distance(to_coord(route.entry_x), to_coord(route.entry_y), to_coord(route.terminal_x), to_coord(route.terminal_y));
            const int steps = std::max(1, static_cast<int>(std::ceil(length / 100.0f)));
            for (int step = 0; step <= steps; ++step) {
                const float along = static_cast<float>(step) / static_cast<float>(steps);
                check(distance(to_coord(building.x), to_coord(building.y), to_coord(route.entry_x) + (to_coord(route.terminal_x) - to_coord(route.entry_x)) * along,
                               to_coord(route.entry_y) + (to_coord(route.terminal_y) - to_coord(route.entry_y)) * along) >= 160.0f, "clear of a transport route");
            }
        }
        for (const auto& point : roads) check(distance(to_coord(building.x), to_coord(building.y), point.first, point.second) >= 40.0f, "clear of a road");
    }
}

TEST(buildings_block_the_ground_they_stand_on) {
    World with_layout;
    ScenarioDefinition bare = load();
    bare.layout.present = false;
    World without(bare);
    check(without.simulation.layout().buildings.empty() && without.simulation.road_network().segments().empty(), "a scenario without a layout has none");
    const auto& buildings = with_layout.simulation.layout().buildings;
    int blocked = 0;
    for (const GeneratedBuilding& building : buildings) {
        const auto& nav = with_layout.simulation.pathfinding();
        if (!nav.is_walkable(nav.to_grid_x(building.x), nav.to_grid_y(building.y))) ++blocked;
    }
    check(blocked > static_cast<int>(buildings.size()) / 2, "most buildings sit on ground that units can no longer cross");
}

TEST(village_feeders_each_join_the_grid_by_one_line_and_open_no_new_route) {
    World world;
    const auto& grid = world.simulation.power_grid();
    check(grid.nodes().size() == 12 + world.simulation.layout().feeders_built, "one new node per feeder");
    check(grid.lines().size() == 10 + world.simulation.layout().feeders_built, "and one new line per feeder");
    check(world.simulation.layout().feeders_built >= 5, "villages are fed");
    for (const auto& [id, line] : grid.lines()) {
        if (id < 500) continue;
        check(line.to == id && line.from != id && line.owner == -1 && line.intact, "a feeder is an intact civilian branch ending at its village");
    }
}

TEST(a_village_cluster_draws_only_from_its_own_stream) {
    World base;
    ScenarioDefinition changed = load();
    const LayoutCluster moved = changed.layout.clusters.back();
    changed.layout.clusters.back().seed += 1;
    World other(changed);
    const auto far_from_it = [&moved](const GeneratedBuilding& b) {
        return distance(to_coord(b.x), to_coord(b.y), to_coord(moved.center_x), to_coord(moved.center_y)) > std::max(to_coord(moved.spread_x), to_coord(moved.spread_y)) * 1.5f + 100.0f;
    };
    std::vector<std::pair<float, float>> a, b;
    for (const auto& building : base.simulation.layout().buildings) if (far_from_it(building)) a.push_back({to_coord(building.x), to_coord(building.y)});
    for (const auto& building : other.simulation.layout().buildings) if (far_from_it(building)) b.push_back({to_coord(building.x), to_coord(building.y)});
    check(a == b && !a.empty(), "every other village is unchanged when one village's seed changes");
    check(base.simulation.layout().buildings.size() != 0, "(and there are villages)");
}

TEST(other_map_sizes_still_make_a_valid_deterministic_layout) {
    for (const double scale : {0.25, 0.5, 2.0}) {
        World first(load(scale)), second(load(scale));
        ScenarioDefinition bare_definition = load(scale);
        bare_definition.layout.present = false;
        World bare(bare_definition);
        check(first.simulation.full_state_hash() == second.simulation.full_state_hash(), "the same size gives the same layout");
        check(!first.simulation.layout().buildings.empty() && first.simulation.layout().roads_built > 0, "and it is not empty");
        for (const GeneratedBuilding& building : first.simulation.layout().buildings) {
            check(bare.simulation.is_land_position(building.x, building.y), "on land at any size");
        }
    }
}
