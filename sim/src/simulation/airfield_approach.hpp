#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

#include "mow/sim/bytes.hpp"
#include "mow/sim/fixed.hpp"
#include "mow/sim/trig.hpp"
#include "simulation/coord.hpp"
#include "util/state_io.hpp"

namespace rts {

// Metres, seconds and radians. The site origin is NOT the runway centre.
// Inspired by SupCom's Winged/MinAirspeed/TurnSpeed/BankFactor separation;
// these are our own metre-scale approach rules, not its engine or game assets.
inline constexpr Coord kAirfieldRunwayOffsetX = -55;

// The path a landing aircraft flies: a quintic curve from where it is to a fix 1800 m out on the
// runway line, a straight final, a flare, and a rollout to rest. Since S15 the curve, the distance
// flown and the clocks are Fixed, the angles come from the trig tables, and nothing here calls the
// C library; `pose` stays in Coord because the flight code outside this class still reads and
// writes it directly (it moves with the aircraft slice).
class AirfieldApproach {
    using Fixed = mow::sim::Fixed;
    using Angle = mow::sim::Angle;
    struct Point { Fixed x, y; };
    std::array<Point, 6> controls_{};
    std::array<Fixed, 257> lengths_{};
    Fixed distance_;
    Fixed roll_time_;
    Fixed sign_ = Fixed::one();
    Fixed runway_x_, runway_y_;
    Fixed cruise_ = Fixed::from_int(100);
    static constexpr Fixed kFinalLength = Fixed::from_int(1580);   // fix at 1800, touchdown at 220
    static constexpr Fixed kRollLength = Fixed::from_int(220);
    static constexpr Fixed kLandingSpeed = Fixed::from_int(70);
    static constexpr Fixed kCruiseHeight = Fixed::from_int(160);

    // The curve is walked with t held to 24 bits, not the 16 of Fixed: the whole path is about
    // 5 km long, and 16 bits would put the aircraft on a 0.08 m grid along it. Positions use
    // this; the derivatives (heading and bank, which only need a direction) use plain Fixed.
    static constexpr int kCurveBits = 24;
    static Fixed lerp_q24(Fixed from, Fixed to, std::int64_t t_q24) {
        const std::int64_t delta = to.raw() - from.raw();   // coordinates stay within 40 km: far from overflow
        return Fixed::from_raw(from.raw() + ((delta * t_q24 + (std::int64_t{1} << (kCurveBits - 1))) >> kCurveBits));
    }
    template<size_t N>
    static Point evaluate_q24(std::array<Point, N> points, std::int64_t t_q24) {
        for (size_t n = N - 1; n > 0; --n)
            for (size_t i = 0; i < n; ++i)
                points[i] = {lerp_q24(points[i].x, points[i + 1].x, t_q24), lerp_q24(points[i].y, points[i + 1].y, t_q24)};
        return points[0];
    }
    template<size_t N>
    static Point evaluate(std::array<Point, N> points, Fixed t) {
        return evaluate_q24(points, t.raw() << (kCurveBits - Fixed::kFractionBits));
    }
    Point curve(std::int64_t t_q24) const { return evaluate_q24(controls_, t_q24); }

public:
    struct Pose {
        Coord x = 0, y = 0, altitude = 160, heading = 0, pitch = 0, bank = 0, speed = 0;
        bool finished = false;
    } pose;

    AirfieldApproach() = default;
    AirfieldApproach(Coord start_x, Coord start_y, Coord heading, Coord airfield_x, Coord airfield_y, Coord speed) {
        const Fixed x = to_fixed(start_x), y = to_fixed(start_y);
        const Fixed ay = to_fixed(airfield_y);
        runway_x_ = to_fixed(airfield_x) + to_fixed(kAirfieldRunwayOffsetX);
        runway_y_ = ay;
        sign_ = y >= ay ? Fixed::one() : -Fixed::one();
        cruise_ = mow::sim::clamp(to_fixed(speed), kLandingSpeed, Fixed::from_int(120));
        const Point fix{runway_x_, runway_y_ + sign_ * Fixed::from_int(1800)};
        const Fixed handle = mow::sim::clamp(mow::sim::length(fix.x - x, fix.y - y) * Fixed::from_ratio(28, 100),
                                             Fixed::from_int(1000), Fixed::from_int(4000));
        // Quintic entry has zero curvature at both ends: no bank snap where
        // cruise joins the turn or where the turn joins the straight final.
        const Angle angle = to_angle(heading);
        const Fixed east = mow::sim::sin(angle) * handle, north = mow::sim::cos(angle) * handle;
        controls_ = {{{x, y},
            {x + east, y + north},
            {x + east * Fixed::from_int(2), y + north * Fixed::from_int(2)},
            {fix.x, fix.y + sign_ * Fixed::from_int(2000)}, {fix.x, fix.y + sign_ * Fixed::from_int(1000)}, fix}};
        Point before = controls_[0];
        for (size_t i = 1; i < lengths_.size(); ++i) {
            const Point point = curve(static_cast<std::int64_t>(i) * ((std::int64_t{1} << kCurveBits) / static_cast<std::int64_t>(lengths_.size() - 1)));
            lengths_[i] = lengths_[i - 1] + mow::sim::length(point.x - before.x, point.y - before.y);
            before = point;
        }
        pose = {start_x, start_y, to_coord(kCruiseHeight), heading, 0, 0, to_coord(cruise_), false};
    }

    // Every field, so a flight in progress can be hashed and saved: the Fixed state as raw
    // integers, then the pose the rest of the simulation reads.
    void write(mow::sim::ByteWriter& out) const {
        for (const Point& point : controls_) { out.i64(point.x.raw()); out.i64(point.y.raw()); }
        for (const Fixed length : lengths_) out.i64(length.raw());
        out.i64(distance_.raw()); out.i64(roll_time_.raw()); out.i64(sign_.raw());
        out.i64(runway_x_.raw()); out.i64(runway_y_.raw()); out.i64(cruise_.raw());
        state_io::put_f32(out, pose.x); state_io::put_f32(out, pose.y); state_io::put_f32(out, pose.altitude);
        state_io::put_f32(out, pose.heading); state_io::put_f32(out, pose.pitch); state_io::put_f32(out, pose.bank);
        state_io::put_f32(out, pose.speed);
        out.boolean(pose.finished);
    }

    bool read(mow::sim::ByteReader& in) {
        const auto fixed = [&in]() { return Fixed::from_raw(in.i64()); };
        for (Point& point : controls_) { point.x = fixed(); point.y = fixed(); }
        for (Fixed& length : lengths_) length = fixed();
        distance_ = fixed(); roll_time_ = fixed(); sign_ = fixed();
        runway_x_ = fixed(); runway_y_ = fixed(); cruise_ = fixed();
        pose.x = state_io::get_f32(in); pose.y = state_io::get_f32(in); pose.altitude = state_io::get_f32(in);
        pose.heading = state_io::get_f32(in); pose.pitch = state_io::get_f32(in); pose.bank = state_io::get_f32(in);
        pose.speed = state_io::get_f32(in);
        pose.finished = in.boolean();
        return in.ok();
    }

    // Flies for `seconds` (one tick is 0.05). Distances are worked out from milliseconds, so a
    // 50 ms tick at 100 m/s is exactly 5 m rather than 5.0003 (0.05 is not a binary fraction).
    void advance(Coord seconds) {
        if (pose.finished) return;
        const Fixed step_ms = to_fixed(seconds * 1000);
        const Fixed step_seconds = step_ms / Fixed::from_int(1000);
        const Fixed curve_length = lengths_.back();
        const Fixed touchdown = curve_length + kFinalLength;
        Fixed speed = cruise_;
        if (distance_ > curve_length) {
            const Fixed fraction = mow::sim::clamp((distance_ - curve_length) / kFinalLength, Fixed::zero(), Fixed::one());
            speed = cruise_ + (kLandingSpeed - cruise_) * fraction;
        }
        const Fixed roll_total = Fixed::from_int(2) * kRollLength / kLandingSpeed;
        if (distance_ < touchdown) {
            distance_ = mow::sim::min(touchdown, distance_ + speed * step_ms / Fixed::from_int(1000));
        } else {
            // Constant braking on the ground: finite forward motion until rest.
            roll_time_ = mow::sim::min(roll_total, roll_time_ + step_seconds);
            const Fixed brake = kLandingSpeed * kLandingSpeed / (Fixed::from_int(2) * kRollLength);
            distance_ = touchdown + kLandingSpeed * roll_time_ - brake * roll_time_ * roll_time_ / Fixed::from_int(2);
            speed = mow::sim::max(Fixed::zero(), kLandingSpeed - brake * roll_time_);
        }
        Point point;
        Angle heading = sign_ < Fixed::zero() ? Angle::zero() : Angle::half();
        Fixed altitude = kCruiseHeight;
        Angle pitch = Angle::zero(), bank = Angle::zero();
        if (distance_ < curve_length) {
            const auto it = std::upper_bound(lengths_.begin(), lengths_.end(), distance_);
            const size_t i = std::clamp<size_t>(static_cast<size_t>(it - lengths_.begin()), 1, lengths_.size() - 1);
            const Fixed span = lengths_[i] - lengths_[i - 1];
            // How far along the table entry we are, to 24 bits, then t over the whole curve.
            const std::int64_t within_q24 = span > Fixed::zero()
                ? ((distance_.raw() - lengths_[i - 1].raw()) << kCurveBits) / span.raw() : 0;
            const std::int64_t t_q24 = ((static_cast<std::int64_t>(i) - 1) * (std::int64_t{1} << kCurveBits) + within_q24) /
                                       static_cast<std::int64_t>(lengths_.size() - 1);
            const Fixed t = Fixed::from_raw(t_q24 >> (kCurveBits - Fixed::kFractionBits));
            point = curve(t_q24);
            std::array<Point, 5> first{};
            std::array<Point, 4> second{};
            for (size_t j = 0; j < first.size(); ++j)
                first[j] = {(controls_[j + 1].x - controls_[j].x) * Fixed::from_int(5), (controls_[j + 1].y - controls_[j].y) * Fixed::from_int(5)};
            for (size_t j = 0; j < second.size(); ++j)
                second[j] = {(first[j + 1].x - first[j].x) * Fixed::from_int(4), (first[j + 1].y - first[j].y) * Fixed::from_int(4)};
            const Point derivative = evaluate(first, t);
            const Point acceleration = evaluate(second, t);
            const Fixed dx = derivative.x, dy = derivative.y, ddx = acceleration.x, ddy = acceleration.y;
            const Fixed pace = mow::sim::length(dx, dy);
            // Flying from +y toward +x is heading zero: atan2(dx, dy).
            heading = mow::sim::atan2(dx, dy);
            if (pace > Fixed::zero()) {
                // bank = atan(v^2 * curvature / g), curvature = cross / pace^3. Divided in two steps
                // and multiplied by v^2 before the last division, so the small ratio keeps all its
                // fractional bits (curvature itself is about 1e-4, near the resolution of Fixed).
                const Fixed cross = dx * ddy - dy * ddx;
                const Fixed sideways = cross / pace;
                const Fixed argument = sideways * speed * speed / (pace * pace * Fixed::from_ratio(981, 100));
                const Angle tilt = mow::sim::atan2(argument, Fixed::one());
                const std::int32_t limit = static_cast<std::int32_t>(to_angle(static_cast<Coord>(0.45)).turn32);
                const std::int32_t signed_tilt = static_cast<std::int32_t>(tilt.turn32);
                bank = Angle::from_raw(static_cast<std::uint32_t>(std::clamp(signed_tilt, -limit, limit)));
            }
        } else {
            const Fixed final_distance = distance_ - curve_length;
            point = {runway_x_, runway_y_ + sign_ * (Fixed::from_int(1800) - final_distance)};
            const Fixed t = mow::sim::clamp(final_distance / kFinalLength, Fixed::zero(), Fixed::one());
            // Smooth flare, no vertical drop after stopping. The descent is
            // tied to forward travel, never to render-frame wall time.
            altitude = kCruiseHeight * (Fixed::one() - t * t * (Fixed::from_int(3) - Fixed::from_int(2) * t));
            pitch = mow::sim::atan2(-kCruiseHeight * Fixed::from_int(6) * t * (Fixed::one() - t) / kFinalLength, Fixed::one());
        }
        const bool finished = roll_time_ >= roll_total;
        pose = {to_coord(point.x), to_coord(point.y), to_coord(altitude), to_radians(heading), to_radians(pitch),
                to_radians(bank), to_coord(speed), finished};
    }
};
} // namespace rts
