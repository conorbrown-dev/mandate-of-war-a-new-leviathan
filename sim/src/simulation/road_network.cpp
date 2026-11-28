#include "simulation/road_network.hpp"
#include "util/host_io.hpp"

#include <algorithm>

#include "data/json_parser.hpp"
#include "data/parsed_numbers.hpp"
#include "mow/sim/ticks.hpp"
#include "simulation/legacy_single.hpp"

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
            return value && value->type() == data::JsonValue::Type::Number && data::finite_as_single(value->as_number())
                ? data::fixed_through_single(value->as_number()) : fallback;
        };
        result.width = mow::sim::max(Fixed::one(), number("width", result.width));
        // The price goes from the parsed number straight to Amount.
        if (const auto cost = parsed->get("material_cost"); cost && cost->type() == data::JsonValue::Type::Number &&
            data::finite_as_single(cost->as_number())) {
            result.material_cost = mow::sim::max(Amount::zero(), data::amount_from_data(cost->as_number()));
        }
        result.construction_time_base_seconds = mow::sim::max(Fixed::from_ratio(1, 10), number("construction_time_base_seconds", result.construction_time_base_seconds));
        result.construction_time_per_meter = mow::sim::max(Fixed::zero(), number("construction_time_per_meter", result.construction_time_per_meter));
        result.traversal_cost = mow::sim::clamp(number("traversal_cost", result.traversal_cost), Fixed::from_ratio(1, 4), Fixed::from_int(4));
        return result;
    }();
    return settings;
}

Fixed road_build_seconds(Fixed length) {
    using legacy::Single;
    const RoadSettings& settings = get_road_settings();
    return (Single::from_fixed(settings.construction_time_base_seconds) +
            Single::from_fixed(length) * Single::from_fixed(settings.construction_time_per_meter)).to_fixed();
}

uint32_t road_build_ticks(Fixed seconds) {
    if (seconds <= Fixed::zero()) return 0;
    const Fixed tick_ms = Fixed::from_int(mow::sim::kTickMilliseconds);
    const Fixed step = tick_ms / (seconds * Fixed::from_int(1000));
    if (step <= Fixed::zero()) return 0;
    return static_cast<uint32_t>((Fixed::kOneRaw + step.raw() - 1) / step.raw());
}

bool RoadNetwork::queue(EntityId engineer, FactionId owner, Fixed start_x, Fixed start_y,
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
    segment.total_ticks = road_build_ticks(build_time_seconds);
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

bool RoadNetwork::add_completed(Fixed start_x, Fixed start_y, Fixed end_x, Fixed end_y, Fixed width) {
    if (width <= Fixed::zero()) return false;
    // queue() wants a builder, so it is given a placeholder that is cleared at once; it also joins the road to its neighbours.
    if (!queue(EntityId{0}, FactionId::ELITE_PRECISION, start_x, start_y, end_x, end_y, Fixed::one())) return false;
    auto& segment = segments_.back();
    segment.engineer = INVALID_ENTITY;
    segment.width = width;
    segment.done_ticks = segment.total_ticks;
    segment.completed = true;
    return true;
}

std::vector<RoadSegment> RoadNetwork::update() {
    std::vector<RoadSegment> completed;
    for (auto& segment : segments_) {
        if (segment.completed || segment.total_ticks == 0) continue;
        if (++segment.done_ticks >= segment.total_ticks) {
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
