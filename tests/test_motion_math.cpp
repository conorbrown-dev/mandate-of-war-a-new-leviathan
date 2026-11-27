// The movement arithmetic (S17), checked against the C library it replaced. Tests may use
// floating point freely; the simulation does not.

#include <cmath>
#include <numbers>
#include <stdexcept>
#include <string>

#include "mow/sim/rng.hpp"
#include "simulation/motion_math.hpp"
#include "test_framework.hpp"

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
    // Headings are still stored as float radians (until S24), so every tick converts them in
    // and out; that must not make them creep.
    mow::sim::Pcg32 rng(17, 3);
    for (int i = 0; i < 5000; ++i) {
        float heading = (static_cast<float>(rng.bounded(6283185)) - 3141592.0f) / 1000000.0f;
        const float start = heading;
        for (int tick = 0; tick < 200; ++tick) heading = to_radians(to_angle(heading));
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

TEST(point_distances_at_the_coord_edge_match_the_c_library) {
    mow::sim::Pcg32 rng(20, 1);
    for (int i = 0; i < 20000; ++i) {
        const auto place = [&rng] { return static_cast<float>(static_cast<int>(rng.bounded(160001)) - 80000) * 0.25f; };
        const float ax = place(), ay = place(), bx = place(), by = place();
        const double exact = std::hypot(static_cast<double>(bx) - ax, static_cast<double>(by) - ay);
        check(std::abs(motion::distance_between(ax, ay, bx, by) - exact) < 0.005 + exact * 1e-7, "the same distance");
        const float reach = static_cast<float>(rng.bounded(40000)) * 0.25f;
        if (std::abs(exact - reach) > 0.001) check(motion::in_reach(ax, ay, bx, by, reach) == (exact <= reach), "the same side of the circle");
    }
    check(motion::in_reach(0.0f, 0.0f, 300.0f, 400.0f, 500.0f) && !motion::in_reach(0.0f, 0.0f, 300.0f, 400.0f, 499.99f),
          "exactly on the circle is within it");
}

TEST(spiral_placement_angles_agree_with_the_c_library_even_after_many_turns) {
    // Paradrops and sea landings place units on a golden-angle spiral: the angle is a running
    // count times 2.4 radians, millions of radians late in a long match.
    for (const std::uint32_t count : {0u, 1u, 7u, 100u, 5000u, 123456u, 4000000u}) {
        const float angle = static_cast<float>(count) * 2.39996323f;
        const motion::Angle bearing = to_angle(angle);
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

TEST(counting_the_steps_that_cover_a_length_matches_the_c_library) {
    for (const float exact : {0.0f, 1.0f, 5.0f, 600.0f}) check(motion::ceil_to_int(exact) == static_cast<std::int64_t>(exact), "whole numbers stay");
    mow::sim::Pcg32 rng(22, 1);
    for (int i = 0; i < 20000; ++i) {
        const float value = static_cast<float>(rng.bounded(4000000)) / 1024.0f;
        check(motion::ceil_to_int(value) == static_cast<std::int64_t>(std::ceil(value)), "the same count");
    }
}

TEST(a_point_part_of_the_way_along_a_line_matches_the_c_library) {
    // Road samples use this in place of std::lerp, whose formula differs between libraries.
    mow::sim::Pcg32 rng(21, 1);
    for (int i = 0; i < 20000; ++i) {
        const auto place = [&rng] { return static_cast<float>(static_cast<int>(rng.bounded(160001)) - 80000) * 0.25f; };
        const float a = place(), b = place();
        const float fraction = static_cast<float>(rng.bounded(1001)) / 1000.0f;
        check(std::abs(motion::along(a, b, fraction) - std::lerp(a, b, fraction)) < 0.005f, "within 5 mm anywhere on the largest map");
        check(motion::along(a, b, 0.0f) == a && std::abs(motion::along(a, b, 1.0f) - b) < 0.005f, "it starts and ends at the ends");
    }
}
