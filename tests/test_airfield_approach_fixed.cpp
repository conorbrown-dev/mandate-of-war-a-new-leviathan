// The airfield approach (S15d), measured against the floating-point original it replaced.
// The original is kept below as the reference. It is the standard the fixed-point version is held to,
// and it is the only place left that still calls the C library for this.

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <stdexcept>

#include "mow/sim/bytes.hpp"
#include "simulation/airfield_approach.hpp"
#include "test_framework.hpp"
#include "fx.hpp"

using namespace rts;

namespace {

void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

struct ReferenceApproach {
    struct P { double x = 0, y = 0; };
    std::array<P, 6> controls{};
    std::array<double, 257> lengths{};
    double distance = 0, roll_time = 0, sign = 1, runway_x = 0, runway_y = 0, cruise = 100;
    static constexpr double kFinal = 1580, kRoll = 220, kLanding = 70;
    struct Out { double x, y, altitude, heading, pitch, bank, speed; bool finished; } pose{};

    template <size_t N> static P eval(std::array<P, N> p, double t) {
        for (size_t n = N - 1; n > 0; --n)
            for (size_t i = 0; i < n; ++i)
                p[i] = {p[i].x * (1 - t) + p[i + 1].x * t, p[i].y * (1 - t) + p[i + 1].y * t};
        return p[0];
    }

    ReferenceApproach(double x, double y, double heading, double ax, double ay, double speed) {
        runway_x = ax + fl(kAirfieldRunwayOffsetX);
        runway_y = ay;
        sign = y >= ay ? 1 : -1;
        cruise = std::clamp(speed, kLanding, 120.0);
        const P fix{runway_x, runway_y + sign * 1800};
        const double handle = std::clamp(std::hypot(fix.x - x, fix.y - y) * 0.28, 1000.0, 4000.0);
        controls = {{{x, y}, {x + std::sin(heading) * handle, y + std::cos(heading) * handle},
                     {x + std::sin(heading) * handle * 2, y + std::cos(heading) * handle * 2},
                     {fix.x, fix.y + sign * 2000}, {fix.x, fix.y + sign * 1000}, fix}};
        P before = controls[0];
        for (size_t i = 1; i < lengths.size(); ++i) {
            const P q = eval(controls, double(i) / (lengths.size() - 1));
            lengths[i] = lengths[i - 1] + std::hypot(q.x - before.x, q.y - before.y);
            before = q;
        }
    }

    void advance(double seconds) {
        const double curve_length = lengths.back(), touchdown = curve_length + kFinal;
        double speed = cruise;
        if (distance > curve_length) speed = cruise + (kLanding - cruise) * std::clamp((distance - curve_length) / kFinal, 0.0, 1.0);
        if (distance < touchdown) {
            distance = std::min(touchdown, distance + speed * seconds);
        } else {
            roll_time = std::min(2 * kRoll / kLanding, roll_time + seconds);
            const double brake = kLanding * kLanding / (2 * kRoll);
            distance = touchdown + kLanding * roll_time - 0.5 * brake * roll_time * roll_time;
            speed = std::max(0.0, kLanding - brake * roll_time);
        }
        P point;
        double heading = -sign > 0 ? 0 : std::numbers::pi, altitude = 160, pitch = 0, bank = 0;
        if (distance < curve_length) {
            auto it = std::upper_bound(lengths.begin(), lengths.end(), distance);
            const size_t i = std::clamp<size_t>(it - lengths.begin(), 1, lengths.size() - 1);
            const double t = (i - 1 + (distance - lengths[i - 1]) / (lengths[i] - lengths[i - 1])) / (lengths.size() - 1);
            point = eval(controls, t);
            std::array<P, 5> first{};
            std::array<P, 4> second{};
            for (size_t j = 0; j < 5; ++j) first[j] = {(controls[j + 1].x - controls[j].x) * 5, (controls[j + 1].y - controls[j].y) * 5};
            for (size_t j = 0; j < 4; ++j) second[j] = {(first[j + 1].x - first[j].x) * 4, (first[j + 1].y - first[j].y) * 4};
            const P d = eval(first, t), dd = eval(second, t);
            const double curvature = (d.x * dd.y - d.y * dd.x) / std::pow(std::hypot(d.x, d.y), 3);
            heading = std::atan2(d.x, d.y);
            bank = std::clamp(std::atan(speed * speed * curvature / 9.81), -0.45, 0.45);
        } else {
            const double fd = distance - curve_length;
            point = {runway_x, runway_y + sign * (1800 - fd)};
            const double t = std::clamp(fd / kFinal, 0.0, 1.0);
            altitude = 160 * (1 - t * t * (3 - 2 * t));
            pitch = std::atan(-160 * 6 * t * (1 - t) / kFinal);
        }
        pose = {point.x, point.y, altitude, heading, pitch, bank, speed, roll_time >= 2 * kRoll / kLanding};
    }
};

double angle_gap(double a, double b) { return std::abs(std::remainder(a - b, 2 * std::numbers::pi)); }

// The approach as the game makes one, from the float figures the cases are written in.
AirfieldApproach approach_of(float x, float y, float heading, float ax, float ay, float speed) {
    return AirfieldApproach(fx(x), fx(y), to_angle(heading), fx(ax), fx(ay), fx(speed));
}
// Its pose in the reference's numbers.
ReferenceApproach::Out seen(const AirfieldApproach::Pose& pose) {
    return {fl(pose.x), fl(pose.y), fl(pose.altitude), fl(pose.heading), fl(pose.pitch), fl(pose.bank), fl(pose.speed), pose.finished};
}

}  // namespace

TEST(the_fixed_point_approach_flies_the_same_path_as_the_floating_point_original) {
    struct Case { float x, y, heading, ax, ay, speed; };
    const Case cases[] = {
        {-15500.0f, -5400.0f, 0.0f, -15500.0f, -1000.0f, 100.0f},         // from the north, heading straight in
        {-15200.0f, 4400.0f, 3.14159265f, -15500.0f, 1000.0f, 90.0f},      // from the south, heading away: a long turn
        {-17000.0f, -9000.0f, 1.2f, -15500.0f, -1000.0f, 120.0f},          // off to the side, at the fastest cruise
        {-14000.0f, 6000.0f, -2.0f, -15500.0f, 1000.0f, 70.0f},            // slowest cruise, heading away
    };
    for (const Case& c : cases) {
        AirfieldApproach fixed = approach_of(c.x, c.y, c.heading, c.ax, c.ay, c.speed);
        ReferenceApproach reference(c.x, c.y, c.heading, c.ax, c.ay, c.speed);
        double worst_position = 0, worst_altitude = 0, worst_heading = 0, worst_bank = 0, worst_pitch = 0, worst_speed = 0;
        int fixed_lands = -1, reference_lands = -1;
        for (int tick = 1; tick <= 20 * 600 && (fixed_lands < 0 || reference_lands < 0); ++tick) {
            if (fixed_lands < 0) fixed.advance();
            if (reference_lands < 0) reference.advance(0.05);
            if (fixed_lands < 0 && fixed.pose.finished) fixed_lands = tick;
            if (reference_lands < 0 && reference.pose.finished) reference_lands = tick;
            if (fixed_lands >= 0 || reference_lands >= 0) continue;   // compared while both are still flying
            const ReferenceApproach::Out flown = seen(fixed.pose);
            worst_position = std::max(worst_position, std::hypot(flown.x - reference.pose.x, flown.y - reference.pose.y));
            worst_altitude = std::max(worst_altitude, std::abs(flown.altitude - reference.pose.altitude));
            worst_heading = std::max(worst_heading, angle_gap(flown.heading, reference.pose.heading));
            worst_bank = std::max(worst_bank, std::abs(flown.bank - reference.pose.bank));
            worst_pitch = std::max(worst_pitch, std::abs(flown.pitch - reference.pose.pitch));
            worst_speed = std::max(worst_speed, std::abs(flown.speed - reference.pose.speed));
        }
        check(fixed_lands > 0 && reference_lands > 0, "both land");
        check(std::abs(fixed_lands - reference_lands) <= 2, "within two ticks of when the original lands");
        check(worst_position < 1.0, "the path is within a metre of the original over a flight of kilometres");
        check(worst_altitude < 0.05, "altitude within 5 cm");
        check(worst_heading < 0.003, "heading within 0.17 degrees");
        check(worst_bank < 0.003 && worst_pitch < 0.003, "bank and pitch within 0.003 radians");
        check(worst_speed < 0.05, "speed within 5 cm/s");
    }
}

TEST(a_fixed_point_approach_flies_identically_twice_and_after_a_save) {
    AirfieldApproach a = approach_of(-15200.0f, 4400.0f, 3.14159265f, -15500.0f, 1000.0f, 95.0f);
    AirfieldApproach b = approach_of(-15200.0f, 4400.0f, 3.14159265f, -15500.0f, 1000.0f, 95.0f);
    for (int tick = 0; tick < 900; ++tick) {
        a.advance();
        b.advance();
    }
    mow::sim::ByteWriter first, second;
    a.write(first);
    b.write(second);
    check(first.data() == second.data(), "two flights from the same start are the same bytes");
    AirfieldApproach loaded;
    mow::sim::ByteReader in(first.data());
    check(loaded.read(in) && in.remaining() == 0, "a flight in progress reads back");
    for (int tick = 0; tick < 1500; ++tick) {
        a.advance();
        loaded.advance();
    }
    mow::sim::ByteWriter after_a, after_loaded;
    a.write(after_a);
    loaded.write(after_loaded);
    check(after_a.data() == after_loaded.data(), "and flies on exactly as the one that was never saved");
}
