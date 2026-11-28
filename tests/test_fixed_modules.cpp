// Stage D, slice S15: the modules that now hold their state and do their arithmetic in Fixed.
// Terrain's own tests are in test_terrain.cpp; the spatial grid and airfield approach follow here.

#include <cmath>
#include <limits>
#include <stdexcept>

#include "mow/sim/bytes.hpp"
#include "simulation/off_road.hpp"
#include "simulation/road_network.hpp"
#include "util/state_io.hpp"
#include "test_framework.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }
Fixed m(int metres) { return Fixed::from_int(metres); }
bool queue_road(RoadNetwork& roads, EntityId engineer, FactionId owner, float sx, float sy, float ex, float ey, float seconds) {
    return roads.queue(engineer, owner, to_fixed(sx), to_fixed(sy), to_fixed(ex), to_fixed(ey), to_fixed(seconds));
}
}  // namespace

TEST(a_road_takes_exactly_the_ticks_its_build_time_says) {
    RoadNetwork roads;
    check(queue_road(roads, 7, FactionId::ELITE_PRECISION, 0, 0, 500, 0, 10.0f), "queued");   // 10 s is 200 ticks
    for (int tick = 1; tick < 200; ++tick) {
        check(roads.update().empty(), "not finished before its time");
    }
    check(!roads.segments()[0].completed && roads.segments()[0].done_ticks == 199 && roads.segments()[0].total_ticks == 200,
          "199 ticks: still building");
    const auto done = roads.update();
    check(done.size() == 1 && done[0].completed && roads.segments()[0].done_ticks == 200, "tick 200 finishes it");
    check(roads.update().empty(), "and it is reported once");
}

TEST(roads_whose_ends_meet_are_connected_and_others_are_not) {
    RoadNetwork roads;
    const Fixed reach = get_road_settings().width * Fixed::from_ratio(3, 2);   // 1.5 widths
    const Coord near_gap = to_coord(reach) - 0.5f, far_gap = to_coord(reach) + 0.5f;
    check(queue_road(roads, 1, FactionId::ELITE_PRECISION, 0, 0, 1000, 0, 5.0f), "first road");
    check(queue_road(roads, 1, FactionId::ELITE_PRECISION, 1000 + near_gap, 0, 2000, 0, 5.0f), "second starts just inside the reach");
    check(queue_road(roads, 1, FactionId::ELITE_PRECISION, 3000 + far_gap, 500, 4000, 500, 5.0f), "third is far from both");
    const auto& s = roads.segments();
    check(s[0].connected_segments == std::vector<uint32_t>{s[1].id} && s[1].connected_segments == std::vector<uint32_t>{s[0].id},
          "the two that meet know each other, both ways");
    check(s[2].connected_segments.empty(), "the distant one joins nothing");
    check(queue_road(roads, 1, FactionId::ELITE_PRECISION, 1000 + far_gap + 1000, 0, 5000, 0, 5.0f) && s[0].connected_segments.size() == 1,
          "a road just outside the reach does not join");
}

TEST(roads_refuse_what_cannot_be_built) {
    RoadNetwork roads;
    check(!queue_road(roads, INVALID_ENTITY, FactionId::ELITE_PRECISION, 0, 0, 10, 10, 5.0f), "no builder");
    check(!queue_road(roads, 1, FactionId::ELITE_PRECISION, 0, 0, 10, 10, 0.0f), "no build time");
    check(!queue_road(roads, 1, FactionId::ELITE_PRECISION, 0, 0, 10, 10, -3.0f), "negative build time");
    check(!roads.add_completed(m(0), m(0), m(10), m(10), m(0)) && !roads.add_completed(m(0), m(0), m(10), m(10), m(-5)),
          "scenery with no width");
    check(roads.segments().empty(), "nothing was added");
    check(roads.add_completed(m(0), m(0), m(100), m(0), m(9)) && roads.segments()[0].completed &&
              roads.segments()[0].engineer == INVALID_ENTITY && roads.segments()[0].width == Fixed::from_int(9) &&
              roads.segments()[0].done_ticks == roads.segments()[0].total_ticks,
          "scenery is finished, owned by nobody, and keeps its own width");
}

TEST(a_road_network_round_trips_as_integers) {
    RoadNetwork a;
    queue_road(a, 3, FactionId::MASS_WARFARE, -100.25f, 20.5f, 400.125f, 90.0f, 12.0f);
    queue_road(a, 4, FactionId::ELITE_PRECISION, 400.0f, 90.0f, 800.0f, 90.0f, 3.0f);
    a.add_completed(m(0), m(0), m(50), m(50), m(7));
    for (int i = 0; i < 30; ++i) a.update();
    mow::sim::ByteWriter out;
    a.write(out);
    RoadNetwork b;
    mow::sim::ByteReader in(out.data());
    check(b.read(in) && in.remaining() == 0, "read what was written");
    mow::sim::ByteWriter again;
    b.write(again);
    check(again.data() == out.data(), "and writes it back byte for byte");
    check(b.segments().size() == 3 && b.segments()[0].done_ticks == a.segments()[0].done_ticks &&
              b.segments()[0].total_ticks == a.segments()[0].total_ticks, "same progress");
    b.update();
    a.update();
    check(b.segments()[0].done_ticks == a.segments()[0].done_ticks, "and keeps building the same way");
}

TEST(off_road_settings_are_fixed_and_unit_factors_come_out_in_a_fixed_order) {
    const auto& settings = get_off_road_settings();
    check(settings.wear_per_meter > Fixed::zero() && settings.maximum_speed_penalty <= Fixed::from_ratio(9, 10) &&
              settings.road_wear_multiplier <= Fixed::one(), "settings are inside their limits");
    check(std::abs(to_coord(off_road_unit_factor(UnitType::ELITE_MAIN_BATTLE_TANK)) - 0.8f) < 1e-3f, "a known unit factor");
    check(off_road_unit_factor(UnitType::INDUSTRIAL_ENGINEERING) > off_road_unit_factor(UnitType::ELITE_MAIN_BATTLE_TANK),
          "an engineering vehicle wears the ground more than a tank");
    check(off_road_unit_factor(static_cast<UnitType>(250)) == Fixed::one(), "a type with no factor is 1");
    UnitType previous = settings.unit_factors.begin()->first;
    bool first = true;
    for (const auto& [type, factor] : settings.unit_factors) {
        check(first || previous < type, "ascending by unit type, whatever the library");
        check(factor >= Fixed::from_ratio(1, 10) && factor <= Fixed::from_int(4), "every factor is clamped");
        previous = type;
        first = false;
    }
}

#include "spatial/spatial_grid.hpp"
#include "fx.hpp"

TEST(the_spatial_grid_answers_who_is_near_in_ascending_ids_with_exact_edges) {
    SpatialGrid grid(to_fixed(100.0f));
    grid.insert(9, fx(0), fx(0));
    grid.insert(3, fx(60), fx(80));          // exactly 100 from the origin: on the edge, inside
    grid.insert(5, fx(60.01f), fx(80.0f));   // a hair beyond
    grid.insert(7, fx(-99.5f), fx(0));
    grid.insert(1, fx(250), fx(250));
    check(grid.position_count() == 5, "five units");
    check(grid.query_in_region(Fixed::from_int(0), Fixed::from_int(0), to_fixed(100.0f)) == std::vector<EntityId>({3, 7, 9}), "inside, ascending, edge included");
    check(grid.query_in_region(Fixed::from_int(0), Fixed::from_int(0), to_fixed(99.5f)) == std::vector<EntityId>({7, 9}) && grid.query_in_region(Fixed::from_int(0), Fixed::from_int(0), to_fixed(99.0f)) == std::vector<EntityId>({9}), "a smaller circle, edge still included");
    check(grid.query_in_region(Fixed::from_int(0), Fixed::from_int(0), to_fixed(0.0f)) == std::vector<EntityId>({9}), "a point");
    check(grid.query_all() == std::vector<EntityId>({1, 3, 5, 7, 9}), "everyone, ascending");

    // Cells are found by exact floor division, also below zero: -100 is the first point of cell -1.
    grid.insert(11, fx(-100.0f), fx(-100.0f));
    check(grid.query_in_region(to_fixed(-100.0f), to_fixed(-100.0f), to_fixed(0.0f)) == std::vector<EntityId>({11}), "on a negative cell edge");
    grid.insert(12, fx(-0.0001f), fx(0.0f));
    check(grid.query_in_region(Fixed::from_int(0), Fixed::from_int(0), to_fixed(1.0f)) == std::vector<EntityId>({9, 12}), "just across zero is still near zero");

    grid.update(3, fx(1000), fx(1000));
    check(grid.query_in_region(Fixed::from_int(0), Fixed::from_int(0), to_fixed(100.0f)) == std::vector<EntityId>({7, 9, 12}) && grid.query_in_region(Fixed::from_int(1000), Fixed::from_int(1000), to_fixed(5.0f)) == std::vector<EntityId>({3}),
          "a unit that moved to another cell is only there");
    grid.update(3, fx(1001), fx(1000));
    check(grid.query_in_region(Fixed::from_int(1000), Fixed::from_int(1000), to_fixed(5.0f)) == std::vector<EntityId>({3}), "and moving inside its cell keeps it");
    grid.remove(3);
    grid.remove(3);
    grid.remove(424242);
    check(grid.position_count() == 6 && grid.query_in_region(Fixed::from_int(1000), Fixed::from_int(1000), to_fixed(50.0f)).empty(), "removing twice, or something never there, is harmless");
    grid.insert(7, fx(5000), fx(5000));
    check(grid.position_count() == 6 && grid.query_in_region(Fixed::from_int(5000), Fixed::from_int(5000), to_fixed(1.0f)) == std::vector<EntityId>({7}), "inserting again moves it");
    grid.clear();
    check(grid.position_count() == 0 && grid.query_all().empty(), "cleared");
}

// Distances are compared exactly. Compared as rounded squares, everything within 3.9 mm of a point
// came out at no distance from it, so a search of no radius found units millimetres away.
TEST(a_spatial_query_does_not_round_a_few_millimetres_to_nothing) {
    SpatialGrid grid(Fixed::from_int(100));
    grid.insert(1, fx(0), fx(0));
    grid.insert(2, fx(0.001f), fx(0.0f));   // 66 raw units east
    const Fixed zero = Fixed::zero();
    check(grid.query_in_region(zero, zero, zero) == std::vector<EntityId>({1}), "only the one at the point");
    check(grid.query_in_region(zero, zero, Fixed::from_raw(65)) == std::vector<EntityId>({1}), "one raw unit short");
    check(grid.query_in_region(zero, zero, Fixed::from_raw(66)) == std::vector<EntityId>({1, 2}), "and exactly there");
    check(grid.query_in_region(zero, zero, -Fixed::one()).empty(), "a negative radius reaches nothing");
}

TEST(the_spatial_grid_state_does_not_depend_on_the_order_things_arrived_in) {
    const auto build = [](bool backwards) {
        SpatialGrid grid(to_fixed(100.0f));
        for (int n = 0; n < 40; ++n) {
            const int id = backwards ? 40 - n : n + 1;
            grid.insert(static_cast<EntityId>(id), fx(static_cast<Coord>((id * 37) % 400 - 200)), fx(static_cast<Coord>((id * 91) % 300 - 150)));
        }
        mow::sim::ByteWriter out;
        grid.write(out);
        return out.data();
    };
    check(build(false) == build(true), "the same units in the same places save to the same bytes");
}

TEST(the_spatial_grid_round_trips_and_refuses_a_state_that_cannot_exist) {
    SpatialGrid a(to_fixed(100.0f));
    for (EntityId id = 1; id <= 25; ++id) a.insert(id, fx(static_cast<float>(id) * 53.7f - 600.0f), fx(static_cast<float>(id) * -29.3f + 200.0f));
    a.remove(4);
    mow::sim::ByteWriter out;
    a.write(out);
    SpatialGrid b;
    mow::sim::ByteReader in(out.data());
    check(b.read(in) && in.remaining() == 0, "read what was written");
    mow::sim::ByteWriter again;
    b.write(again);
    check(again.data() == out.data(), "and it writes back byte for byte");
    check(b.query_in_region(Fixed::from_int(0), Fixed::from_int(0), to_fixed(500.0f)) == a.query_in_region(Fixed::from_int(0), Fixed::from_int(0), to_fixed(500.0f)), "same answers");
    b.update(25, Fixed::zero(), Fixed::zero());
    check(b.query_in_region(Fixed::from_int(0), Fixed::from_int(0), to_fixed(1.0f)).back() == 25, "and it keeps working after a load");

    // A different cell size makes every saved cell wrong for the positions it holds: refused, not guessed at.
    auto resized = out.data();
    resized[3] ^= 0x40;
    SpatialGrid wrong_size;
    mow::sim::ByteReader resized_in(resized);
    check(!wrong_size.read(resized_in), "a cell size that does not match the saved cells is refused");
    // A unit listed in a cell its position does not belong to is refused.
    mow::sim::ByteWriter forged;
    forged.i64(Fixed::from_int(100).raw());
    forged.u32(1);
    forged.i64(5); forged.i64(5);          // cell (5, 5)
    forged.u32(1); forged.u32(2);          // one member, id 2
    forged.u32(1);
    forged.u32(2); forged.i64(Fixed::from_int(10).raw()); forged.i64(Fixed::from_int(10).raw());   // but it is at (10, 10): cell (0, 0)
    SpatialGrid refused;
    mow::sim::ByteReader forged_in(forged.data());
    check(!refused.read(forged_in), "a unit in the wrong cell is refused");
    // An absurd id would make the id-indexed table enormous.
    mow::sim::ByteWriter huge;
    huge.i64(Fixed::from_int(100).raw());
    huge.u32(0);
    huge.u32(1);
    huge.u32(0xFFFFFF00u); huge.i64(0); huge.i64(0);
    SpatialGrid refused_huge;
    mow::sim::ByteReader huge_in(huge.data());
    check(!refused_huge.read(huge_in), "an absurd id is refused");
}

TEST(a_fixed_is_saved_as_its_raw_count_in_eight_little_endian_bytes) {
    for (const std::int64_t value : {std::int64_t{0}, std::int64_t{1}, std::int64_t{-1}, std::int64_t{0x0102030405060708},
                                     Fixed::kMaxRaw, Fixed::kMinRaw}) {
        mow::sim::ByteWriter out;
        rts::state_io::put_fixed(out, Fixed::from_raw(value));
        const auto& bytes = out.data();
        if (bytes.size() != 8) throw std::runtime_error("eight bytes");
        for (std::size_t i = 0; i < 8; ++i) {
            if (bytes[i] != static_cast<std::uint8_t>(static_cast<std::uint64_t>(value) >> (8 * i)))
                throw std::runtime_error("little-endian");
        }
        mow::sim::ByteReader in(bytes);
        if (rts::state_io::get_fixed(in).raw() != value || !in.ok() || in.remaining() != 0)
            throw std::runtime_error("read back unchanged");
    }
}
