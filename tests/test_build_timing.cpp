// The ticks on which build jobs finish: every unit and structure build time in the data, and
// earthworks, whose length is worked out from the ground. The numbers are what the floating-point
// rules gave; the user chose to keep every finishing tick.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "map/heightfield_file.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/road_network.hpp"
#include "simulation/simulation.hpp"
#include "simulation/terrain.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"
#include "support/production_rig.hpp"

using namespace rts;

namespace {

void verify(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

// ---- The rules as the floating-point code had them ------------------------------------------

// Active ticks a job of this many seconds took: progress grew by 0.05 / seconds a tick, as a
// single, and the job was done once it came within 0.0001 of whole.
int old_ticks(float seconds) {
    constexpr float kTickSeconds = 50.0f / 1000.0f;
    float progress = 0.0f;
    for (int tick = 1; tick <= 100000; ++tick) {
        const float fraction = std::min(kTickSeconds / seconds, 1.0f - progress);
        const float after = progress + fraction;
        if (after >= 1.0f - 0.0001f) return tick;
        progress = after;
    }
    return -1;
}

// How long levelling this footprint took: 6 s and 2 s for each metre of mean depth, at most 90 s,
// over 25 heights, all summed and divided as singles.
float old_earthworks_seconds(const Terrain& terrain, float x, float y, float footprint_x, float footprint_y) {
    const float half_x = footprint_x * 0.5f, half_y = footprint_y * 0.5f;
    const float sample_x = footprint_x / 4.0f, sample_y = footprint_y / 4.0f;
    float heights[5][5]{};
    float total_height = 0.0f;
    for (int row = 0; row < 5; ++row) {
        for (int column = 0; column < 5; ++column) {
            heights[row][column] = fl(terrain.height_at(fx(x - half_x + sample_x * static_cast<float>(column)),
                                                            fx(y - half_y + sample_y * static_cast<float>(row))));
            total_height += heights[row][column];
        }
    }
    const float pad = total_height / 25.0f;
    float total_depth = 0.0f;
    for (int row = 0; row < 5; ++row) {
        for (int column = 0; column < 5; ++column) total_depth += std::abs(heights[row][column] - pad);
    }
    return std::min(90.0f, 6.0f + (total_depth / 25.0f) * 2.0f);
}

// ---- Measuring ------------------------------------------------------------------------------

// A bare production line with a deep store, so that nothing but the clock holds a job back.
struct Line {
    ProductionRig production;
    static constexpr EntityId kLine = 5, kStore = 6;
    explicit Line(FactionId faction) {
        Storage store{};
        store.tactical.materials = {Amount::from_int(10000000), Amount::from_int(10000000), Amount::zero()};
        store.tactical.fuel = {Amount::from_int(10000000), Amount::from_int(10000000)};
        production.add_tactical_storage(kStore, store);
        ProductionLine line{};
        line.storage_id = kStore;
        line.max_jobs = 5;
        production.add_production_line(kLine, line);
        production.add_faction_production_line(faction, kLine);
    }
    // Updates until the job at the head is done; -1 if it is not done in `limit` ticks.
    int ticks_to_finish(int limit) {
        for (int tick = 1; tick <= limit; ++tick) {
            production.update_all();
            if (!production.get_completed_constructions().empty()) {
                production.clear_completed_constructions();
                return tick;
            }
        }
        return -1;
    }
};

// Finishing ticks by build time in milliseconds, for every unit in the data.
std::map<int, int> unit_ticks() {
    std::map<int, int> result;
    std::vector<int> ids;
    for (const auto& [type, prototype] : get_unit_prototypes()) ids.push_back(static_cast<int>(type));
    std::sort(ids.begin(), ids.end());
    for (const int id : ids) {
        const auto type = static_cast<UnitType>(id);
        const auto& prototype = get_unit_prototypes().at(type);
        if (prototype.cargo_transport) continue;   // never built
        Line line(prototype.faction);
        verify(line.production.queue_unit(Line::kLine, prototype.faction, type), "queued " + prototype.name);
        const float seconds = std::bit_cast<float>(prototype.build_time_seconds.bits());   // the same single
        const int ticks = line.ticks_to_finish(5000);
        verify(ticks == (seconds > 0 ? old_ticks(seconds) : -1), prototype.name + " does not finish when it used to");
        const int milliseconds = static_cast<int>(std::lround(seconds * 1000.0f));
        const auto [found, added] = result.emplace(milliseconds, ticks);
        verify(added || found->second == ticks, prototype.name + " differs from another unit of the same build time");
    }
    return result;
}

// ---- Earthworks on shaped ground ------------------------------------------------------------

constexpr float kWorld = 40000.0f;
constexpr float kSpacing = kWorld / 319.0f;

// A repeatable ripple of a few decimetres, so that no height is a round number.
float ripple(int row, int column) {
    const auto mixed = static_cast<std::uint32_t>(row * 7919 + column * 104729) * 2654435761u;
    return static_cast<float>((mixed >> 12) % 100000u) / 137000.0f;
}

// Ground whose slope grows steadily from `low` to `high`, eastward or southward.
std::string write_ramp(const char* name, bool eastward, float low, float high, float base) {
    std::vector<float> data(320 * 320, 0.0f);
    std::vector<float> profile(320, base);
    for (int index = 1; index < 320; ++index) {
        const float slope = low + (high - low) * static_cast<float>(index) / 319.0f;
        profile[index] = profile[index - 1] + kSpacing * slope;
    }
    for (int row = 0; row < 320; ++row) {
        for (int column = 0; column < 320; ++column) {
            data[row * 320 + column] = profile[eastward ? column : row] + ripple(row, column);
        }
    }
    const std::string path = temp_file(name);
    write_heightfield(path, 320, 320, data);
    return path;
}

struct Job {
    int ticks;          // active ticks the earthworks took
    float old_seconds;  // what the old rules made of the same ground
};

// Orders a structure at each site, through the command, and times the earthworks of those that need
// them. `step_through` runs the whole simulation and also checks the ground is levelled on that tick.
std::vector<Job> earthworks_jobs(const std::string& terrain_path, std::uint8_t type, float footprint_x, float footprint_y,
                                 const std::vector<std::pair<int, int>>& sites, bool step_through) {
    Simulation simulation;
    simulation.start();
    test_access(simulation).configure_world_size(fx(kWorld), fx(kWorld));
    test_access(simulation).enable_ai(false);
    const auto side = FactionId::ELITE_PRECISION;
    const EntityId post = test_access(simulation).create_faction_base(side, fx(-19000.0f), fx(-19000.0f));
    verify(post != INVALID_ENTITY, "the command post is placed");
    test_access(simulation).terrain().load_from_file(terrain_path);
    std::vector<Job> jobs;
    for (const auto& [x, y] : sites) {
        auto& store = test_access(simulation).production_manager().storages().at(post).tactical;
        store.materials = {Amount::from_int(1000000), Amount::from_int(1000000), Amount::zero()};
        store.fuel = {Amount::from_int(1000000), Amount::from_int(1000000)};
        // The site and footprint the order will have: snapped to the build grid, whole build cells.
        const construction::GridFootprint cells = simulation.snap_structure_site(type, fx(static_cast<float>(x)), fx(static_cast<float>(y)));
        verify(cells.cells_x > 0 && fl(cells.half_x) * 2.0f >= footprint_x && fl(cells.half_y) * 2.0f >= footprint_y,
               "the footprint is whole build cells, rounded up");
        const float seconds = old_earthworks_seconds(test_access(simulation).terrain(), fl(cells.x), fl(cells.y),
                                                     fl(cells.half_x) * 2.0f, fl(cells.half_y) * 2.0f);
        const std::uint32_t revision = test_access(simulation).terrain().revision();
        if (simulation.issue_faction_structure_command(side, type, fx(static_cast<float>(x)), fx(static_cast<float>(y))) != 1) continue;
        simulation.step();   // the command is carried out and the job takes its first tick
        auto& queue = test_access(simulation).production_manager().production_lines().at(post).queue;
        if (queue.empty() || queue.front().structure_type != EARTHWORKS_JOB) {
            queue = {};
            continue;
        }
        int ticks = 1;
        if (step_through) {
            while (test_access(simulation).terrain().revision() == revision && ticks < 5000) {
                simulation.step();
                ++ticks;
            }
            verify(test_access(simulation).terrain().revision() == revision + 1, "the ground is levelled when the earthworks finish");
            verify(queue.size() == 1, "and the structure is next");
        } else {
            while (queue.size() == 2 && ticks < 5000) {
                test_access(simulation).production_manager().update_all();
                ++ticks;
            }
            test_access(simulation).production_manager().clear_completed_constructions();
        }
        queue = {};
        jobs.push_back({ticks, seconds});
    }
    return jobs;
}

// Sites on a grid 1.5 km apart, so that no levelling reaches another's samples.
std::vector<std::pair<int, int>> site_grid(int columns, int rows, int step_x, int step_y) {
    std::vector<std::pair<int, int>> sites;
    for (int row = 0; row < rows; ++row) {
        for (int column = 0; column < columns; ++column) {
            sites.emplace_back(-(columns - 1) * step_x / 2 + column * step_x + 7 * row + column % 3,
                               -(rows - 1) * step_y / 2 + row * step_y + 11 * column);
        }
    }
    return sites;
}

struct Spread {
    int lowest = 100000, highest = 0, sum = 0, capped = 0;
};
Spread spread(const std::vector<Job>& jobs) {
    Spread result;
    for (const Job& job : jobs) {
        result.lowest = std::min(result.lowest, job.ticks);
        result.highest = std::max(result.highest, job.ticks);
        result.sum += job.ticks;
        result.capped += job.old_seconds == 90.0f ? 1 : 0;
    }
    return result;
}
void print(const char* what, const std::vector<Job>& jobs) {
    const Spread s = spread(jobs);
    std::cout << "  PIN " << what << " earthworks: " << jobs.size() << " sites, " << s.lowest << " to " << s.highest
              << " ticks, " << s.sum << " in all, " << s.capped << " at the longest\n";
}

void check_jobs(const std::vector<Job>& jobs, const std::string& what) {
    for (const Job& job : jobs) {
        verify(job.ticks == old_ticks(job.old_seconds), what + ": " + std::to_string(job.old_seconds) + " s took " +
               std::to_string(job.ticks) + " ticks, not " + std::to_string(old_ticks(job.old_seconds)));
    }
}
// The counts the floating-point code gave over the whole grid.
void check_spread(const std::vector<Job>& jobs, std::size_t sites, int lowest, int highest, int sum, int capped,
                  const std::string& what) {
    const Spread s = spread(jobs);
    verify(jobs.size() == sites && s.lowest == lowest && s.highest == highest && s.sum == sum && s.capped == capped,
           what + ": the grid's earthworks have changed length");
}

// ---- Roads ----------------------------------------------------------------------------------

// How many ticks a road took: its time in seconds was 8 and a rounded 1/300 for each metre, summed
// as singles and then rounded to 1/65536; each tick added 50 / (seconds x 1000), also rounded to
// 1/65536, until the bar was full. (So a 12 km road takes 964 ticks, not 960.)
int old_road_ticks(float sx, float sy, float ex, float ey) {
    const auto& settings = get_road_settings();
    const float length = distance_between(sx, sy, ex, ey);
    const float seconds = fl(settings.construction_time_base_seconds) + length * fl(settings.construction_time_per_meter);
    const Fixed step = Fixed::from_int(50) / (fx(seconds) * Fixed::from_int(1000));
    Fixed progress;
    for (int tick = 1; tick <= 100000; ++tick) {
        progress = mow::sim::min(Fixed::one(), progress + step);
        if (progress >= Fixed::one()) return tick;
    }
    return -1;
}

}  // namespace

TEST(a_road_of_any_length_is_finished_on_the_same_tick_as_before) {
    Simulation simulation;
    simulation.start();
    test_access(simulation).configure_world_size(fx(kWorld), fx(kWorld));
    test_access(simulation).enable_ai(false);
    const auto side = FactionId::INDUSTRIAL_EXPERIMENTAL;
    const EntityId post = test_access(simulation).create_faction_base(side, fx(-19000.0f), fx(-19000.0f));
    const int engineer = test_access(simulation).create_unit_with_type(fx(-19000.0f), fx(-18900.0f), UnitType::INDUSTRIAL_ENGINEERING, side);
    verify(post != INVALID_ENTITY && engineer > 0, "a post and an engineer");
    auto& store = test_access(simulation).production_manager().storages().at(post).tactical;
    store.materials = {Amount::from_int(1000000), Amount::from_int(1000000), Amount::zero()};
    struct Order { float sx, sy, ex, ey; };
    std::vector<Order> orders;
    // 400 roads from 130 m to 11.9 km, each at its own slant, all built at once.
    for (int index = 0; index < 400; ++index) {
        const int along = 130 + index * 29 + index % 7;
        const int across = (index * 83) % (1 + along / 3);
        const float sx = static_cast<float>(-15000 + index % 11), sy = static_cast<float>(-14000 + index * 70);
        orders.push_back({sx, sy, sx + static_cast<float>(along), sy + static_cast<float>(across)});
    }
    for (const Order& o : orders) {
        verify(simulation.issue_queue_road_command(static_cast<EntityId>(engineer), side, fx(o.sx), fx(o.sy), fx(o.ex), fx(o.ey)) == 1,
               "the road is ordered");
    }
    std::vector<int> ticks(orders.size(), 0);
    for (int tick = 1; tick <= 1200; ++tick) {
        simulation.step();
        const auto& segments = simulation.road_network().segments();
        verify(segments.size() == orders.size(), "every road is under way from the first tick");
        for (std::size_t i = 0; i < segments.size(); ++i) {
            if (segments[i].completed && ticks[i] == 0) ticks[i] = tick;
        }
    }
    int lowest = 100000, highest = 0, sum = 0, off_nominal = 0;
    for (std::size_t i = 0; i < orders.size(); ++i) {
        const Order& o = orders[i];
        const int expected = old_road_ticks(o.sx, o.sy, o.ex, o.ey);
        verify(ticks[i] == expected, "road " + std::to_string(i) + " took " + std::to_string(ticks[i]) + " ticks, not " +
                                     std::to_string(expected));
        lowest = std::min(lowest, ticks[i]);
        highest = std::max(highest, ticks[i]);
        sum += ticks[i];
        const float nominal = (8.0f + distance_between(o.sx, o.sy, o.ex, o.ey) / 300.0f) * 20.0f;
        off_nominal += std::abs(ticks[i] - static_cast<int>(std::ceil(nominal))) > 1 ? 1 : 0;
    }
    std::cout << "  PIN roads: " << lowest << " to " << highest << " ticks, " << sum << " in all, " << off_nominal
              << " more than a tick from the nominal time\n";
    verify(lowest == 169 && highest == 950 && sum == 223416 && off_nominal == 139, "the roads' build ticks have changed");
}

TEST(every_unit_in_the_data_finishes_building_on_the_same_tick_as_before) {
    const auto ticks = unit_ticks();
    for (const auto& [milliseconds, count] : ticks) std::cout << "  PIN unit " << milliseconds << " ms: " << count << '\n';
    const std::map<int, int> expected{{5000, 100}, {6000, 120}, {7500, 150}, {8000, 160}, {10000, 200},
                                      {12000, 240}, {15000, 300}, {18000, 360}, {20000, 400}, {25000, 500},
                                      {28000, 560}, {30000, 600}, {60000, 1200}};
    verify(ticks == expected, "the build times in the data and their ticks");
}

TEST(each_structure_finishes_building_on_the_same_tick_as_before) {
    const float seconds[4] = {20.0f, 28.0f, 36.0f, 24.0f};
    const int expected[4] = {400, 560, 720, 480};
    for (std::uint8_t type = 0; type < 4; ++type) {
        Line line(FactionId::ELITE_PRECISION);
        verify(line.production.queue_structure(Line::kLine, FactionId::ELITE_PRECISION, type), "a structure is queued");
        const int ticks = line.ticks_to_finish(5000);
        std::cout << "  PIN structure " << int(type) << ": " << ticks << '\n';
        verify(ticks == old_ticks(seconds[type]) && ticks == expected[type], "a structure does not finish when it used to");
    }
}

TEST(earthworks_for_an_outpost_finish_on_the_same_tick_as_before) {
    const std::string ramp = write_ramp("timing_ramp_east.json", true, 0.44f, 0.71f, 100.0f);
    const auto jobs = earthworks_jobs(ramp, 0, 60.0f, 60.0f, site_grid(24, 6, 1500, 1500), false);
    print("outpost", jobs);
    check_jobs(jobs, "outpost");
    // Pinned again for the build grid: each site is snapped and the 60 m footprint is two 31.25 m
    // cells (62.5 m), so the ground under it is deeper. Every job still matches the float timing.
    check_spread(jobs, 144, 464, 642, 79545, 0, "outpost");
}

TEST(earthworks_for_an_airfield_finish_on_the_same_tick_as_before_up_to_the_longest) {
    const std::string ramp = write_ramp("timing_ramp_airfield.json", true, 0.40f, 0.70f, 100.0f);
    const auto jobs = earthworks_jobs(ramp, 2, 250.0f, 750.0f, site_grid(24, 4, 1500, 2000), false);
    print("airfield", jobs);
    check_jobs(jobs, "airfield");
    // Pinned again for the build grid: the 250 x 750 m footprint is exactly 8 x 24 cells, but each
    // site is snapped, which moves one site's earthworks by a tick.
    check_spread(jobs, 96, 1385, 1800, 161746, 44, "airfield");
}

TEST(finished_earthworks_level_the_ground_on_the_same_tick_as_before) {
    const std::string ramp = write_ramp("timing_ramp_step.json", true, 0.46f, 0.68f, 100.0f);
    const auto jobs = earthworks_jobs(ramp, 0, 60.0f, 60.0f, site_grid(8, 1, 3000, 1500), true);
    verify(jobs.size() >= 4, "several sites are levelled");
    check_jobs(jobs, "stepped");
}
