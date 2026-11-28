// The movement arithmetic (S17), checked against the C library it replaced. Tests may use
// floating point freely; the simulation does not.

#include <cmath>
#include <cstdio>
#include <numbers>
#include <stdexcept>
#include <string>

#include "content/json/decimal.hpp"
#include "edge/numbers.hpp"
#include "mow/sim/rng.hpp"
#include "simulation/motion_math.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "simulation/movement_tuning.hpp"
#include "spatial/spatial_grid.hpp"

using rts::edge::ticks_covering;

using namespace rts;

TEST(a_timer_in_ticks_ends_on_the_tick_the_millisecond_countdown_did) {
    // The countdown this replaced (S23b): take 50 ms a tick until nothing is left.
    const auto countdown = [](float left) {
        std::uint32_t ticks = 0;
        while (left > 0.0f) { left -= 50.0f; ++ticks; }
        return ticks;
    };
    for (std::uint32_t whole = 0; whole <= 3000; ++whole) {
        const float exact = static_cast<float>(whole) * 50.0f;
        if (ticks_covering(exact) != whole) throw std::runtime_error("an exact number of ticks");
        // A hair under and a hair over, where a division could round the wrong way.
        for (const float near : {std::nextafter(exact, 0.0f), std::nextafter(exact, 1.0e9f)}) {
            if (ticks_covering(near) != countdown(near)) throw std::runtime_error("beside a whole tick");
        }
    }
    mow::sim::Pcg32 rng(23, 1);
    for (int i = 0; i < 20000; ++i) {
        const float ms = static_cast<float>(rng.bounded(4000000)) / 37.0f;
        if (ticks_covering(ms) != countdown(ms)) throw std::runtime_error("any other span");
    }
    if (ticks_covering(-5.0f) != 0 || ticks_covering(std::nanf("")) != 0 || ticks_covering(1.0e20f) != 1000000000u)
        throw std::runtime_error("nothing for a bad span, and a ceiling for an absurd one");
}

namespace {

void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

double real(Fixed v) { return static_cast<double>(v.raw()) / 65536.0; }
Fixed raw(std::int64_t v) { return Fixed::from_raw(v); }
Fixed whole(std::int64_t v) { return Fixed::from_int(v); }
double turns_to_radians(motion::Angle a) {
    return static_cast<double>(static_cast<std::int32_t>(a.turn32)) * 2.0 * std::numbers::pi / 4294967296.0;
}

}  // namespace

TEST(movement_lengths_are_exact_to_a_raw_unit_even_for_tiny_vectors) {
    check(motion::length(whole(3), whole(4)) == whole(5), "three, four, five");
    check(motion::length(whole(-3000), whole(-4000)) == whole(5000), "signs do not matter");
    // 2 mm: its square is below one raw unit, which is why Fixed's own length() gives zero here.
    const Fixed two_mm = raw(131);
    check(motion::length(two_mm, Fixed::zero()) == two_mm, "a 2 mm vector keeps its length");
    check(motion::length(raw(3), raw(4)) == raw(5), "down to raw units");
    mow::sim::Pcg32 rng(17, 1);
    for (int i = 0; i < 20000; ++i) {
        // From millimetres to the 40 km across the largest map.
        const std::int64_t scale = std::int64_t{1} << (rng.bounded(22) + 6);
        const std::int64_t x = static_cast<std::int64_t>(rng.next()) % scale - scale / 2;
        const std::int64_t y = static_cast<std::int64_t>(rng.next()) % scale - scale / 2;
        const double exact = std::sqrt(static_cast<double>(x) * static_cast<double>(x) + static_cast<double>(y) * static_cast<double>(y));
        const double got = static_cast<double>(motion::length(raw(x), raw(y)).raw());
        check(got <= exact + 1e-6 && got > exact - 1.000001, "the true length rounded down to a raw unit");
    }
}

TEST(movement_distance_tests_know_exactly_which_side_of_the_edge_a_point_is) {
    const Fixed three = whole(3), four = whole(4), five = whole(5);
    check(motion::compare_distance(three, four, five) == 0 && motion::within(three, four, five) && !motion::closer_than(three, four, five),
          "on the circle: within it, not closer than it");
    const Fixed one_more = raw(five.raw() + 1), one_less = raw(five.raw() - 1);
    check(motion::closer_than(three, four, one_more), "one raw unit inside");
    check(!motion::within(three, four, one_less), "one raw unit outside");
    check(motion::closer_than(Fixed::zero(), Fixed::zero(), raw(1)) && !motion::closer_than(Fixed::zero(), Fixed::zero(), Fixed::zero()),
          "a point is closer than anything but nothing");
    check(!motion::within(Fixed::zero(), Fixed::zero(), -five), "nothing is within a negative reach");
    check(motion::closer_than(whole(30000), whole(40000), whole(50001)) && !motion::within(whole(30000), whole(40000), whole(49999)),
          "and across a whole map");
}

TEST(one_tick_of_a_whole_number_of_metres_per_second_is_exact) {
    check(motion::per_tick(whole(100)) == whole(5), "100 m/s is 5 m a tick, not 5.0003");
    Fixed travelled;
    for (int tick = 0; tick < 20 * 60; ++tick) travelled += motion::per_tick(whole(70));
    check(travelled == whole(70 * 60), "a minute at 70 m/s is exactly 4200 m");
}

TEST(movement_angles_agree_with_the_c_library) {
    check(real(motion::radians_of(motion::Angle::half())) > 3.14 && std::abs(real(motion::radians_of(motion::Angle::half())) - std::numbers::pi) < 2e-5,
          "a half turn is plus pi, as atan2 gives it");
    check(motion::radians_of(motion::Angle::zero()) == Fixed::zero(), "no turn");
    double worst_radians = 0, worst_round_trip = 0, worst_heading = 0, worst_sine = 0;
    mow::sim::Pcg32 rng(17, 2);
    for (int i = 0; i < 20000; ++i) {
        const motion::Angle angle = motion::Angle::from_raw(rng.next());
        const double expected = turns_to_radians(angle);
        if (angle.turn32 != 0x80000000u) worst_radians = std::max(worst_radians, std::abs(real(motion::radians_of(angle)) - expected));
        const motion::Angle back = motion::angle_of(motion::radians_of(angle));
        worst_round_trip = std::max(worst_round_trip, std::abs(turns_to_radians(back - angle)));
        // A heading from a direction, the way steering takes it: atan2(x, y).
        const double x = static_cast<double>(rng.bounded(2001)) - 1000.0, y = static_cast<double>(rng.bounded(2001)) - 1000.0;
        if (x != 0 || y != 0) {
            const motion::Angle heading = mow::sim::atan2(whole(static_cast<std::int64_t>(x)), whole(static_cast<std::int64_t>(y)));
            worst_heading = std::max(worst_heading, std::abs(std::remainder(turns_to_radians(heading) - std::atan2(x, y), 2 * std::numbers::pi)));
        }
        worst_sine = std::max(worst_sine, std::abs(real(mow::sim::sin(angle)) - std::sin(expected)));
    }
    check(worst_radians < 1.6e-5, "radians within one raw unit");
    check(worst_round_trip < 1.6e-5, "radians and back loses no more than that");
    check(worst_heading < 3e-6, "headings within 3 microradians of atan2");
    check(worst_sine < 2e-5, "sines within a raw unit or so");
}

TEST(a_float_heading_survives_the_trip_through_the_binary_angle) {
    // The data's angles become binary angles (content/json/decimal.hpp) and views are shown them in
    // radians (edge::radians): going there and back must not make a heading creep.
    mow::sim::Pcg32 rng(17, 3);
    for (int i = 0; i < 5000; ++i) {
        float heading = (static_cast<float>(rng.bounded(6283185)) - 3141592.0f) / 1000000.0f;
        const float start = heading;
        for (int tick = 0; tick < 200; ++tick) {
            char text[32];
            std::snprintf(text, sizeof text, "%.9g", static_cast<decltype(1.0)>(heading));   // every bit of a single
            heading = fl(rts::data::Number::parse(text).value().angle_through_single());
        }
        check(std::abs(heading - start) < 1e-6f, "200 round trips move a heading by less than a microradian");
    }
}

TEST(an_orbit_turns_at_the_rate_its_speed_and_radius_give) {
    mow::sim::Pcg32 rng(17, 4);
    for (int i = 0; i < 5000; ++i) {
        const std::int64_t speed = 1 + rng.bounded(400), radius = 400 + rng.bounded(2101);
        const double exact = static_cast<double>(speed) / static_cast<double>(radius) / 20.0;   // radians a tick
        const double got = turns_to_radians(motion::orbit_step(whole(speed), whole(radius)));
        check(std::abs(got - exact) < 1e-8, "to a few billionths of a radian a tick");
    }
    check(motion::orbit_step(whole(100), Fixed::zero()) == motion::Angle::zero(), "no radius, no turn");
}

TEST(point_distances_match_the_c_library) {
    mow::sim::Pcg32 rng(20, 1);
    const auto within = [](float ax, float ay, float bx, float by, float reach) {
        return motion::within(fx(bx) - fx(ax), fx(by) - fx(ay), fx(reach));
    };
    for (int i = 0; i < 20000; ++i) {
        const auto place = [&rng] { return static_cast<float>(static_cast<int>(rng.bounded(160001)) - 80000) * 0.25f; };
        const float ax = place(), ay = place(), bx = place(), by = place();
        const double exact = std::hypot(static_cast<double>(bx) - ax, static_cast<double>(by) - ay);
        check(std::abs(distance_between(ax, ay, bx, by) - exact) < 0.005 + exact * 1e-7, "the same distance");
        const float reach = static_cast<float>(rng.bounded(40000)) * 0.25f;
        if (std::abs(exact - reach) > 0.001) check(within(ax, ay, bx, by, reach) == (exact <= reach), "the same side of the circle");
    }
    check(within(0.0f, 0.0f, 300.0f, 400.0f, 500.0f) && !within(0.0f, 0.0f, 300.0f, 400.0f, 499.99f),
          "exactly on the circle is within it");
}

// The figures movement is tuned with (balance.json, movement and unit_defaults) are the numbers the
// rules always read: each float literal they were written as, to the nearest 1/65536.
TEST(movement_tuning_is_what_the_float_constants_were_read_as) {
    const MovementRules& m = movement::tuning();
    const std::pair<Fixed, float> rows[] = {
        {m.arrival_radius, 0.75f}, {m.minimum_formation_spacing, 3.0f}, {m.maximum_formation_spacing, 100.0f},
        {m.road_march_speed_multiplier, 1.6f}, {m.road_march_minimum_distance, 150.0f},
        {Fixed::from_int(m.contact_cell_meters), 450.0f}, {m.road_march_wear_share, 1.0f / 1.6f},
        {m.separation_resolve_fraction, 0.5f}, {m.separation_max_push, 0.4f}, {m.separation_contact_slack, 1.15f},
        {m.crowded_arrival_distance, 60.0f}, {m.separation_on_spot_fraction, 0.75f}, {m.separation_mover_share, 0.9f},
        {m.yield_overlap_fraction, 0.9f}, {m.separation_deep_fraction, 0.5f}, {m.yield_margin, 0.75f},
        {m.yield_home_arrival, 1.0f}, {m.yield_goal_snap, 3.0f}, {m.yield_turn_penalty, 6.0f},
        {m.yield_reverse_penalty, 12.0f}, {m.formation_hull_spacing, 1.25f},
        {m.turn_crawl_speed_share, 0.18f}, {m.minimum_turning_speed, 0.1f},
    };
    for (const auto& [kept, written] : rows) check(kept == fx(written), "a tuning figure");
    // And a unit nobody tuned steers as before.
    const GroundSteering plain{};
    check(plain.acceleration == fx(5.0f) && plain.deceleration == fx(8.0f) && plain.turn_rate == fx(1.8f) &&
          plain.reverse_preference_threshold == fx(2.2f) && plain.reverse_preference_angle == fx_angle(2.2f),
          "the default steering");
}

TEST(spiral_placement_angles_agree_with_the_c_library_even_after_many_turns) {
    // Paradrops and sea landings place units on a golden-angle spiral: the angle is a running
    // count times 2.4 radians, millions of radians late in a long match.
    for (const std::uint32_t count : {0u, 1u, 7u, 100u, 5000u, 123456u, 4000000u}) {
        const float angle = static_cast<float>(count) * 2.39996323f;
        const motion::Angle bearing = fx_angle(angle);
        check(std::abs(real(mow::sim::cos(bearing)) - std::cos(static_cast<double>(angle))) < 5e-5 &&
                  std::abs(real(mow::sim::sin(bearing)) - std::sin(static_cast<double>(angle))) < 5e-5,
              "the same direction as the library gives for that float angle");
    }
}

TEST(points_spaced_round_a_circle_agree_with_the_c_library) {
    // The AI tries airfield sites and paratroop drops at equal steps round a circle.
    for (std::uint32_t parts = 1; parts <= 120; ++parts) {
        for (std::uint32_t part = 0; part < parts; ++part) {
            const double angle = 2.0 * std::numbers::pi * part / parts;
            const motion::Angle bearing = motion::turn_fraction(part, parts);
            check(std::abs(real(mow::sim::cos(bearing)) - std::cos(angle)) < 2e-5 &&
                      std::abs(real(mow::sim::sin(bearing)) - std::sin(angle)) < 2e-5,
                  "the same direction");
        }
    }
    check(motion::turn_fraction(2, 8) == motion::Angle::from_raw(0x40000000u) &&
              motion::turn_fraction(4, 8) == motion::Angle::half(),
          "quarter and half turns are exact");
}

TEST(along_gives_a_step_of_a_line_exactly) {
    const Fixed a = whole(-20000), b = whole(20000);
    check(motion::along(a, b, 0, 7) == a && motion::along(a, b, 7, 7) == b, "the ends are exact");
    check(motion::along(a, b, 1, 7).raw() == -936228571, "a seventh of 40 km");
    check(motion::along(a, b, 20000, 40000) == Fixed::zero(), "halfway");
    check(motion::along(Fixed::zero(), whole(40000), 999999, 1000000).raw() == 2621437379,
          "a millionth short of 40 km, which a 16-bit fraction cannot tell from 40 km");
    check(motion::along(Fixed::zero(), whole(10), 1, 3).raw() == 218453, "a third of the way out");
    check(motion::along(whole(10), Fixed::zero(), 1, 3).raw() == 436907, "and of the way back");
    check(motion::along(raw(0), raw(-1), 1, 2) == raw(-1), "halves go away from the start");
    check(motion::along(Fixed::zero(), whole(10), 2, 1) == whole(20), "past the end is not clamped");
    check(motion::along(a, b, 3, 0) == b && motion::along(a, b, 3, -1) == b, "no steps to count: the end");
}

TEST(the_nearest_point_of_a_segment_is_exact_over_40_km) {
    const auto at = [](motion::PlanarPoint point, std::int64_t x, std::int64_t y) {
        return point.x.raw() == x && point.y.raw() == y;
    };
    const auto metres = [&](motion::PlanarPoint point, int x, int y) { return point.x == whole(x) && point.y == whole(y); };
    const auto nearest = [](int px, int py, int ax, int ay, int bx, int by) {
        return motion::nearest_on_segment(whole(px), whole(py), whole(ax), whole(ay), whole(bx), whole(by));
    };
    check(metres(nearest(12345, 500, -20000, 0, 20000, 0), 12345, 0), "straight down onto a 40 km line");
    check(metres(nearest(0, 50000, 0, 0, 40000, 30000), 24000, 18000), "a 3-4-5 line, three fifths along");
    // A skew 56 km diagonal. Through a 16-bit fraction the answer is 0.3 m out
    // (131080000, 131043955); the values here are from unbounded integer arithmetic.
    const auto skew = motion::nearest_on_segment(raw(whole(7000).raw() + 12345), raw(whole(-3000).raw() - 999),
                                                 whole(-20000), whole(-20000), whole(20000), whole(19999));
    check(at(skew, 131099792, 131063746), "the skew line");
    check(metres(nearest(-30000, 5, -20000, 0, 20000, 0), -20000, 0), "before the start");
    check(metres(nearest(30000, -5, -20000, 0, 20000, 0), 20000, 0), "past the end");
    check(metres(nearest(-20000, 9000, -20000, 0, 20000, 0), -20000, 0), "square to the start");
    check(metres(nearest(20000, 9000, -20000, 0, 20000, 0), 20000, 0), "square to the end");
    check(metres(nearest(7, 8, 3, 4, 3, 4), 3, 4), "a segment of no length");
    check(metres(nearest(-100, 300, 100, 200, -300, 200), -100, 200), "running the other way");
    check(metres(nearest(12345, 7, -40000, 0, 40000, 0), 12345, 0), "80 km, past the exact limit");
    check(metres(nearest(-7, 12345, 0, 40000, 0, -40000), 0, 12345), "80 km north to south");
    const auto far = motion::nearest_on_segment(Fixed::max(), Fixed::max(), Fixed::min(), Fixed::zero(),
                                                Fixed::max(), Fixed::zero());
    check(far.x == Fixed::max() && far.y == Fixed::zero(), "the extremes of the type are defined");
    // Anything inside a 40 km square: within half of 1/65536 of the real projection, per axis.
    mow::sim::Pcg32 rng(24, 3);
    const auto coordinate = [&rng] {
        return raw(static_cast<std::int64_t>(rng.bounded(40000u * 65536u)) - std::int64_t{20000} * 65536);
    };
    for (int i = 0; i < 20000; ++i) {
        const Fixed px = coordinate(), py = coordinate(), ax = coordinate(), ay = coordinate();
        const Fixed bx = coordinate(), by = coordinate();
        const double dx = real(bx) - real(ax), dy = real(by) - real(ay);
        double t = ((real(px) - real(ax)) * dx + (real(py) - real(ay)) * dy) / (dx * dx + dy * dy);
        t = t < 0 ? 0 : (t > 1 ? 1 : t);
        const auto got = motion::nearest_on_segment(px, py, ax, ay, bx, by);
        const double tolerance = 0.501 / 65536.0;
        if (std::abs(real(got.x) - (real(ax) + dx * t)) > tolerance ||
            std::abs(real(got.y) - (real(ay) + dy * t)) > tolerance) {
            throw std::runtime_error("a random segment, " + std::to_string(i));
        }
    }
}
