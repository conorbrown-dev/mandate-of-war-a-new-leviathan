#pragma once

// Turning the engine's plain, signed numbers into the simulation's types, without Godot, so the
// checks can be tested. gd_extension.cpp only unpacks the Godot types and calls these and the
// simulation's own methods. (These checks were in the simulation's plain C functions until S24b-3.)

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "edge/numbers.hpp"
#include "simulation/simulation.hpp"

namespace rts::bridge {

// The most entities one formation move or one batched pose query may carry.
inline constexpr std::int64_t kMaxBatchEntities = 100000;

// A side from a plain number: 0, 1 or 2.
inline std::optional<FactionId> faction_of(std::int64_t number) {
    if (number < 0 || number > static_cast<std::int64_t>(FactionId::INDUSTRIAL_EXPERIMENTAL)) return std::nullopt;
    return static_cast<FactionId>(number);
}

// The units of one order, all or nothing: nothing for no ids, for more than one tick's commands,
// or if any id is not positive.
inline std::optional<std::vector<EntityId>> order_ids(std::span<const std::int32_t> ids) {
    if (ids.empty() || ids.size() > MAX_COMMANDS_PER_TICK) return std::nullopt;
    std::vector<EntityId> entities;
    entities.reserve(ids.size());
    for (const std::int32_t id : ids) {
        if (id <= 0) return std::nullopt;
        entities.push_back(static_cast<EntityId>(id));
    }
    return entities;
}

// The units of a direct formation move: negative ids are skipped (so the result may be empty).
// Nothing for no ids at all or too many.
inline std::optional<std::vector<EntityId>> formation_ids(std::span<const std::int32_t> ids) {
    if (ids.empty() || ids.size() > static_cast<std::size_t>(kMaxBatchEntities)) return std::nullopt;
    std::vector<EntityId> entities;
    entities.reserve(ids.size());
    for (const std::int32_t id : ids) {
        if (id >= 0) entities.push_back(static_cast<EntityId>(id));
    }
    return entities;
}

// The target of an attack order: a positive number that fits an entity id.
inline std::optional<EntityId> target_id(std::int64_t id) {
    if (id <= 0 || id > std::numeric_limits<std::uint32_t>::max()) return std::nullopt;
    return static_cast<EntityId>(id);
}

// The engine's numbers arrive as doubles and have always been taken at single precision. One that
// is then not a number, or is infinite or beyond the number range, refuses the whole call: there is
// no value to put in its place (a zero would be a place in the middle of the map).

// Sizes the theatre. False, and nothing changes, for a side under a metre or not a number.
inline bool configure_world_size(Simulation& simulation, double width, double height) {
    const float across = static_cast<float>(width), down = static_cast<float>(height);
    const auto fixed_across = edge::fixed_from(across), fixed_down = edge::fixed_from(down);
    if (!fixed_across || !fixed_down || across < 1.0f || down < 1.0f) return false;
    simulation.configure_world_size(*fixed_across, *fixed_down);
    return true;
}

// Whether a unit could stand here. A place that is not a number is not land. The position is rounded
// down, so that it never crosses the edge of a navigation cell.
inline bool is_land_position(const Simulation& simulation, double x, double y) {
    const auto at_x = edge::fixed_floor_from(static_cast<float>(x)), at_y = edge::fixed_floor_from(static_cast<float>(y));
    return at_x && at_y && simulation.is_land_position(*at_x, *at_y);
}

// Closes the ground around a civilian building. The radius is rounded up, and one below nothing is
// refused before that rounding (which would make a very small one nothing, and close a cell).
inline bool block_civilian_area(Simulation& simulation, double x, double y, double radius) {
    const float reach = static_cast<float>(radius);
    const auto at_x = edge::fixed_floor_from(static_cast<float>(x)), at_y = edge::fixed_floor_from(static_cast<float>(y));
    const auto fixed_reach = edge::fixed_ceil_from(reach);
    if (!at_x || !at_y || !fixed_reach || reach < 0.0f) return false;
    simulation.block_civilian_area(*at_x, *at_y, *fixed_reach);
    return true;
}

// Whether a side watches a spot (or, for `airborne`, the sky over it). Nothing is watched at no
// place. The position is rounded down, so that it never crosses the edge of a sight cell.
inline bool can_see(const Simulation& simulation, FactionId faction, double x, double y, bool airborne) {
    const auto at_x = edge::fixed_floor_from(static_cast<float>(x)), at_y = edge::fixed_floor_from(static_cast<float>(y));
    if (!at_x || !at_y) return false;
    return airborne ? simulation.can_see_sky(faction, *at_x, *at_y) : simulation.can_see(faction, *at_x, *at_y);
}

using Points = std::vector<std::pair<Fixed, Fixed>>;

// Whether `player` may ask about this unit's orders: a real side, a positive id, its own unit.
inline bool may_query_orders(const Simulation& simulation, std::int32_t entity_id, int player) {
    const auto side = faction_of(player);
    return side && entity_id > 0 && simulation.may_see_orders(*side, static_cast<EntityId>(entity_id));
}

// The remaining route of the player's own unit, at most `capacity` points. Empty for another
// side's unit, a bad id or side, or a unit with no move order.
inline Points visible_route(const Simulation& simulation, std::int32_t entity_id, int player, std::size_t capacity) {
    Points route;
    if (!may_query_orders(simulation, entity_id, player) ||
        !simulation.get_unit_route(static_cast<EntityId>(entity_id), route)) return {};
    route.resize(std::min(route.size(), capacity));
    return route;
}

// The player's own unit's destination and queued waypoints, at most `capacity` points.
inline Points visible_waypoints(const Simulation& simulation, std::int32_t entity_id, int player, std::size_t capacity) {
    if (!may_query_orders(simulation, entity_id, player)) return {};
    Points waypoints = simulation.get_unit_waypoints(static_cast<EntityId>(entity_id));
    waypoints.resize(std::min(waypoints.size(), capacity));
    return waypoints;
}

}  // namespace rts::bridge
