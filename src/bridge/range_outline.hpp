#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <numeric>
#include <span>
#include <utility>
#include <vector>

// Presentation only: the merged outline of overlapping range circles, drawn by
// godot/project/range_envelope_renderer.gd. It reads nothing from the
// simulation and nothing here may decide anything in a match. It is in C++
// because the script took 15 to 22 ms an outline for 400 units.
namespace rts::bridge {

struct RangeCircle {
    double x = 0.0;
    double y = 0.0;
    double radius = 0.0;
    int pieces = 0;       // equal straight pieces a whole turn is cut into
    int dash_phase = -1;  // 0 or 1 draws every other piece; -1 draws them all
};

struct RangeOutline {
    std::vector<std::pair<double, double>> points;  // line-segment endpoint pairs
    std::size_t tests = 0;                          // circle pairs compared
};

namespace outline_detail {

inline constexpr double kTurn = 2.0 * std::numbers::pi;
// Coincident circles are not "inside" each other, so both are kept.
inline constexpr double kInsideMargin = 0.01;

struct Span {
    double low;
    double high;
};

// The angles of a circle's outline strictly inside another circle. A span of a
// full turn: all of it. An empty one (low >= high): none of it.
inline Span covered_arc(const RangeCircle& circle, const RangeCircle& other) {
    const double other_radius = other.radius - kInsideMargin;
    const double dx = other.x - circle.x;
    const double dy = other.y - circle.y;
    const double distance = std::hypot(dx, dy);
    const double radius = circle.radius;
    if (distance + radius <= other_radius) return {0.0, kTurn};
    if (distance >= radius + other_radius || distance + other_radius <= radius) return {1.0, 0.0};
    const double cosine = (radius * radius + distance * distance - other_radius * other_radius) / (2.0 * radius * distance);
    const double half = std::acos(std::clamp(cosine, -1.0, 1.0));
    const double facing = std::atan2(dy, dx);
    return {facing - half, facing + half};
}

// Keeps a sorted list of separate covered spans.
inline void add_span(std::vector<Span>& spans, Span span) {
    auto at = std::find_if(spans.begin(), spans.end(), [&](const Span& each) { return each.high >= span.low; });
    auto end = at;
    while (end != spans.end() && end->low <= span.high) {
        span = {std::min(span.low, end->low), std::max(span.high, end->high)};
        ++end;
    }
    at = spans.erase(at, end);
    spans.insert(at, span);
}

// Adds a span, splitting it where it passes a full turn.
inline void add_wrapped(std::vector<Span>& spans, Span span) {
    double low = std::fmod(span.low, kTurn);
    if (low < 0.0) low += kTurn;
    const double high = low + (span.high - span.low);
    if (high > kTurn) {
        add_span(spans, {low, kTurn});
        add_span(spans, {0.0, high - kTurn});
    } else {
        add_span(spans, {low, high});
    }
}

}  // namespace outline_detail

inline RangeOutline merged_range_outline(std::span<const RangeCircle> circles) {
    using namespace outline_detail;
    RangeOutline outline;
    const std::size_t total = circles.size();
    // Others are visited in a scattered order, so a circle in the middle of a
    // crowd is found to be covered after a few of them instead of all of them.
    std::size_t stride = std::max<std::size_t>(1, static_cast<std::size_t>(static_cast<double>(total) * 0.618));
    while (total > 0 && std::gcd(stride, total) > 1) ++stride;
    std::vector<Span> covered;
    std::vector<Span> free;
    for (std::size_t index = 0; index < total; ++index) {
        const RangeCircle& circle = circles[index];
        if (!(circle.radius > 0.0) || circle.pieces <= 0) continue;
        covered.clear();
        bool buried = false;
        std::size_t other = index;
        for (std::size_t step = 1; step < total && !buried; ++step) {
            other = (other + stride) % total;
            if (!(circles[other].radius > 0.0)) continue;
            ++outline.tests;
            const Span span = covered_arc(circle, circles[other]);
            if (span.high - span.low >= kTurn) {
                buried = true;
            } else if (span.low < span.high) {
                add_wrapped(covered, span);
                buried = covered.size() == 1 && covered[0].low <= 0.0 && covered[0].high >= kTurn;
            }
        }
        if (buried) continue;
        free.clear();
        double cursor = 0.0;
        for (const Span& span : covered) {
            if (span.low > cursor) free.push_back({cursor, span.low});
            cursor = std::max(cursor, span.high);
        }
        if (cursor < kTurn) free.push_back({cursor, kTurn});
        for (int piece = 0; piece < circle.pieces; ++piece) {
            if (circle.dash_phase >= 0 && piece % 2 != circle.dash_phase) continue;
            const double from = kTurn * piece / circle.pieces;
            const double to = kTurn * (piece + 1) / circle.pieces;
            for (const Span& arc : free) {
                const double low = std::max(from, arc.low);
                const double high = std::min(to, arc.high);
                if (high - low <= 0.000001) continue;
                for (const double angle : {low, high}) {
                    outline.points.emplace_back(circle.x + std::cos(angle) * circle.radius,
                                                circle.y + std::sin(angle) * circle.radius);
                }
            }
        }
    }
    return outline;
}

}  // namespace rts::bridge
