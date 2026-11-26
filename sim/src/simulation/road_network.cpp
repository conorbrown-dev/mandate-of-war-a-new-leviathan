#include "simulation/road_network.hpp"
#include "util/host_io.hpp"

#include <algorithm>

#include "data/json_parser.hpp"

namespace rts {

const RoadSettings& get_road_settings() {
    static const RoadSettings settings = [] {
        RoadSettings result;
        const auto contents = host_io().read_text(host_io().data_path("road_network.json"));
        if (!contents) return result;
        const auto parsed = data::JsonParser::parse(*contents);
        if (!parsed || parsed->type() != data::JsonValue::Type::Object) return result;
        // The data file is read once, as numbers, and held as Fixed from here on.
        const auto number = [&parsed](const char* key, Fixed fallback) {
            const auto value = parsed->get(key);
            return value && value->type() == data::JsonValue::Type::Number && is_finite(static_cast<Coord>(value->as_number()))
                ? to_fixed(static_cast<Coord>(value->as_number())) : fallback;
        };
        result.width = mow::sim::max(Fixed::one(), number("width", result.width));
        result.material_cost = mow::sim::max(Fixed::zero(), number("material_cost", result.material_cost));
        result.construction_time_base_seconds = mow::sim::max(Fixed::from_ratio(1, 10), number("construction_time_base_seconds", result.construction_time_base_seconds));
        result.construction_time_per_meter = mow::sim::max(Fixed::zero(), number("construction_time_per_meter", result.construction_time_per_meter));
        result.traversal_cost = mow::sim::clamp(number("traversal_cost", result.traversal_cost), Fixed::from_ratio(1, 4), Fixed::from_int(4));
        return result;
    }();
    return settings;
}

bool RoadNetwork::queue(EntityId engineer, FactionId owner, Coord start_x, Coord start_y,
                        Coord end_x, Coord end_y, Coord build_time_seconds) {
    if (!is_finite(start_x) || !is_finite(start_y) || !is_finite(end_x) || !is_finite(end_y) ||
        !is_finite(build_time_seconds)) return false;
    return queue_fixed(engineer, owner, to_fixed(start_x), to_fixed(start_y), to_fixed(end_x), to_fixed(end_y),
                       to_fixed(build_time_seconds));
}

bool RoadNetwork::queue_fixed(EntityId engineer, FactionId owner, Fixed start_x, Fixed start_y,
                              Fixed end_x, Fixed end_y, Fixed build_time_seconds) {
    if (engineer == INVALID_ENTITY || build_time_seconds <= Fixed::zero()) return false;
    RoadSegment segment;
    segment.id = next_id_++;
    segment.engineer = engineer;
    segment.owner = owner;
    segment.start_x = start_x;
    segment.start_y = start_y;
    segment.end_x = end_x;
    segment.end_y = end_y;
    segment.width = get_road_settings().width;
    segment.build_time_seconds = build_time_seconds;
    // Two ends are joined when they lie within 1.5 road widths of each other. Squared distances
    // compare exactly and need no square root.
    const auto within = [](Fixed ax, Fixed ay, Fixed bx, Fixed by, Fixed reach) {
        return mow::sim::length_squared(ax - bx, ay - by) <= reach * reach;
    };
    for (auto& existing : segments_) {
        const Fixed tolerance = mow::sim::max(existing.width, segment.width) * Fixed::from_ratio(3, 2);
        const bool connected =
            within(segment.start_x, segment.start_y, existing.start_x, existing.start_y, tolerance) ||
            within(segment.start_x, segment.start_y, existing.end_x, existing.end_y, tolerance) ||
            within(segment.end_x, segment.end_y, existing.start_x, existing.start_y, tolerance) ||
            within(segment.end_x, segment.end_y, existing.end_x, existing.end_y, tolerance);
        if (connected) {
            segment.connected_segments.push_back(existing.id);
            existing.connected_segments.push_back(segment.id);
        }
    }
    segments_.push_back(std::move(segment));
    return true;
}

bool RoadNetwork::add_completed(Coord start_x, Coord start_y, Coord end_x, Coord end_y, Coord width) {
    if (!is_finite(start_x) || !is_finite(start_y) || !is_finite(end_x) || !is_finite(end_y) ||
        !is_finite(width) || width <= 0) return false;
    // queue() wants a builder, so it is given a placeholder that is cleared at once; it also joins the road to its neighbours.
    if (!queue(EntityId{0}, FactionId::ELITE_PRECISION, start_x, start_y, end_x, end_y, 1)) return false;
    auto& segment = segments_.back();
    segment.engineer = INVALID_ENTITY;
    segment.width = to_fixed(width);
    segment.build_progress = Fixed::one();
    segment.completed = true;
    return true;
}

std::vector<RoadSegment> RoadNetwork::update(Coord delta_ms) {
    std::vector<RoadSegment> completed;
    if (!is_finite(delta_ms) || delta_ms <= 0) return completed;
    const Fixed delta = to_fixed(delta_ms);
    const Fixed thousand = Fixed::from_int(1000);
    for (auto& segment : segments_) {
        if (segment.completed) continue;
        segment.build_progress = mow::sim::min(Fixed::one(), segment.build_progress + delta / (segment.build_time_seconds * thousand));
        if (segment.build_progress >= Fixed::one()) {
            segment.completed = true;
            completed.push_back(segment);
        }
    }
    return completed;
}

void RoadNetwork::reset() {
    segments_.clear();
    next_id_ = 1;
}

} // namespace rts
