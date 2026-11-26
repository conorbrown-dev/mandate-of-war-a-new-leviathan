// Stage D, slice S15: the modules that now hold their state and do their arithmetic in Fixed.
// Terrain's own tests are in test_terrain.cpp; the spatial grid and airfield approach follow here.

#include <cmath>
#include <limits>
#include <stdexcept>

#include "mow/sim/bytes.hpp"
#include "simulation/off_road.hpp"
#include "simulation/road_network.hpp"
#include "test_framework.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();
}  // namespace

TEST(a_road_takes_exactly_the_ticks_its_build_time_says) {
    RoadNetwork roads;
    check(roads.queue(7, FactionId::ELITE_PRECISION, 0, 0, 500, 0, 10.0f), "queued");   // 10 s is 200 ticks
    for (int tick = 1; tick < 200; ++tick) {
        check(roads.update(50.0f).empty(), "not finished before its time");
    }
    check(!roads.segments()[0].completed && roads.segments()[0].build_progress < Fixed::one(), "199 ticks: still building");
    const auto done = roads.update(50.0f);
    check(done.size() == 1 && done[0].completed && roads.segments()[0].build_progress == Fixed::one(), "tick 200 finishes it");
    check(roads.update(50.0f).empty(), "and it is reported once");
}

TEST(roads_whose_ends_meet_are_connected_and_others_are_not) {
    RoadNetwork roads;
    const Fixed reach = get_road_settings().width * Fixed::from_ratio(3, 2);   // 1.5 widths
    const Coord near_gap = to_coord(reach) - 0.5f, far_gap = to_coord(reach) + 0.5f;
    check(roads.queue(1, FactionId::ELITE_PRECISION, 0, 0, 1000, 0, 5.0f), "first road");
    check(roads.queue(1, FactionId::ELITE_PRECISION, 1000 + near_gap, 0, 2000, 0, 5.0f), "second starts just inside the reach");
    check(roads.queue(1, FactionId::ELITE_PRECISION, 3000 + far_gap, 500, 4000, 500, 5.0f), "third is far from both");
    const auto& s = roads.segments();
    check(s[0].connected_segments == std::vector<uint32_t>{s[1].id} && s[1].connected_segments == std::vector<uint32_t>{s[0].id},
          "the two that meet know each other, both ways");
    check(s[2].connected_segments.empty(), "the distant one joins nothing");
    check(roads.queue(1, FactionId::ELITE_PRECISION, 1000 + far_gap + 1000, 0, 5000, 0, 5.0f) && s[0].connected_segments.size() == 1,
          "a road just outside the reach does not join");
}

TEST(roads_refuse_what_cannot_be_built) {
    RoadNetwork roads;
    check(!roads.queue(INVALID_ENTITY, FactionId::ELITE_PRECISION, 0, 0, 10, 10, 5.0f), "no builder");
    check(!roads.queue(1, FactionId::ELITE_PRECISION, kNaN, 0, 10, 10, 5.0f), "NaN position");
    check(!roads.queue(1, FactionId::ELITE_PRECISION, 0, 0, kInf, 10, 5.0f), "infinite position");
    check(!roads.queue(1, FactionId::ELITE_PRECISION, 0, 0, 10, 10, 0.0f), "no build time");
    check(!roads.queue(1, FactionId::ELITE_PRECISION, 0, 0, 10, 10, -3.0f), "negative build time");
    check(!roads.add_completed(0, 0, 10, 10, 0.0f) && !roads.add_completed(0, 0, 10, kNaN, 5.0f), "bad scenery");
    check(roads.segments().empty(), "nothing was added");
    check(roads.add_completed(0, 0, 100, 0, 9.0f) && roads.segments()[0].completed &&
              roads.segments()[0].engineer == INVALID_ENTITY && roads.segments()[0].width == Fixed::from_int(9),
          "scenery is finished, owned by nobody, and keeps its own width");
    check(roads.update(kNaN).empty() && roads.update(-50.0f).empty() && roads.update(0.0f).empty(), "bad time passes nothing");
}

TEST(a_road_network_round_trips_as_integers) {
    RoadNetwork a;
    a.queue(3, FactionId::MASS_WARFARE, -100.25f, 20.5f, 400.125f, 90.0f, 12.0f);
    a.queue(4, FactionId::ELITE_PRECISION, 400.0f, 90.0f, 800.0f, 90.0f, 3.0f);
    a.add_completed(0, 0, 50, 50, 7.0f);
    for (int i = 0; i < 30; ++i) a.update(50.0f);
    mow::sim::ByteWriter out;
    a.write(out);
    RoadNetwork b;
    mow::sim::ByteReader in(out.data());
    check(b.read(in) && in.remaining() == 0, "read what was written");
    mow::sim::ByteWriter again;
    b.write(again);
    check(again.data() == out.data(), "and writes it back byte for byte");
    check(b.segments().size() == 3 && b.segments()[0].build_progress == a.segments()[0].build_progress, "same progress");
    b.update(50.0f);
    a.update(50.0f);
    check(b.segments()[0].build_progress == a.segments()[0].build_progress, "and keeps building the same way");
}

TEST(off_road_settings_are_fixed_and_unit_factors_come_out_in_a_fixed_order) {
    const auto& settings = get_off_road_settings();
    check(settings.wear_per_meter > Fixed::zero() && settings.maximum_speed_penalty <= Fixed::from_ratio(9, 10) &&
              settings.road_wear_multiplier <= Fixed::one(), "settings are inside their limits");
    check(std::abs(off_road_unit_factor(UnitType::ELITE_MAIN_BATTLE_TANK) - 0.8f) < 1e-3f, "a known unit factor");
    check(off_road_unit_factor(UnitType::INDUSTRIAL_ENGINEERING) > off_road_unit_factor(UnitType::ELITE_MAIN_BATTLE_TANK),
          "an engineering vehicle wears the ground more than a tank");
    check(off_road_unit_factor(static_cast<UnitType>(250)) == 1.0f, "a type with no factor is 1");
    UnitType previous = settings.unit_factors.begin()->first;
    bool first = true;
    for (const auto& [type, factor] : settings.unit_factors) {
        check(first || previous < type, "ascending by unit type, whatever the library");
        check(factor >= Fixed::from_ratio(1, 10) && factor <= Fixed::from_int(4), "every factor is clamped");
        previous = type;
        first = false;
    }
}
