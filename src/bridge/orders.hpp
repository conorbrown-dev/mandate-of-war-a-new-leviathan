#pragma once

// The orders that name a place, as the engine gives them: doubles, which have always been taken at
// single precision. A place that is then not a number, or is infinite or beyond the number range,
// refuses the whole order: nothing is queued and nothing changes. There is no value to put in its
// place (a zero would be an order to the middle of the map). The side, the unit ids and the types
// are checked by the caller (arguments.hpp); the simulation judges the rest.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "edge/numbers.hpp"
#include "simulation/simulation.hpp"

namespace rts::bridge {

// A position or a length an order names.
inline std::optional<Fixed> order_metres(double value) { return edge::fixed_from(static_cast<float>(value)); }

struct OrderPlace {
    Fixed x, y;
};
inline std::optional<OrderPlace> order_place(double x, double y) {
    const auto at_x = order_metres(x), at_y = order_metres(y);
    if (!at_x || !at_y) return std::nullopt;
    return OrderPlace{*at_x, *at_y};
}

// Commands. Each returns how many units the order was queued for.
inline std::size_t issue_move(Simulation& simulation, const std::vector<EntityId>& ids, FactionId side,
                              double x, double y, double spacing, bool queued) {
    const auto at = order_place(x, y);
    const auto apart = order_metres(spacing);
    return at && apart ? simulation.issue_move_commands(ids, side, at->x, at->y, *apart, queued) : 0;
}

inline std::size_t issue_build(Simulation& simulation, const std::vector<EntityId>& ids, FactionId side,
                               double x, double y, std::int64_t unit_type) {
    const auto at = order_place(x, y);
    return at ? simulation.issue_build_commands(ids, side, at->x, at->y, unit_type) : 0;
}

inline std::size_t issue_harvest(Simulation& simulation, const std::vector<EntityId>& ids, FactionId side, double x, double y) {
    const auto at = order_place(x, y);
    return at ? simulation.issue_harvest_commands(ids, side, at->x, at->y) : 0;
}

inline std::size_t issue_install(Simulation& simulation, const std::vector<EntityId>& ids, FactionId side,
                                 double x, double y, InstallationType type) {
    const auto at = order_place(x, y);
    return at ? simulation.issue_install_commands(ids, side, at->x, at->y, type) : 0;
}

inline bool queue_structure(Simulation& simulation, FactionId side, std::uint8_t structure_type, double x, double y) {
    const auto at = order_place(x, y);
    return at && simulation.issue_faction_structure_command(side, structure_type, at->x, at->y) == 1;
}

inline bool queue_unit(Simulation& simulation, FactionId side, UnitType type, double x, double y) {
    const auto at = order_place(x, y);
    return at && simulation.issue_queue_unit_command(side, type, at->x, at->y) == 1;
}

inline bool engineer_build(Simulation& simulation, EntityId engineer, FactionId side, std::uint16_t build_type,
                           double x, double y, bool queued) {
    const auto at = order_place(x, y);
    return at && simulation.issue_engineer_build_command(engineer, side, build_type, at->x, at->y, queued) == 1;
}

// Where a structure order goes for a click `tolerance` metres inexact, or empty if it is refused
// (Simulation::resolve_structure_site, which decides). A tolerance that is no number allows no
// moving.
inline std::optional<Simulation::SitePlace> resolve_structure_site(const Simulation& simulation, EntityId engineer,
                                                                   std::uint8_t structure_type, double x, double y,
                                                                   double tolerance) {
    const auto at = order_place(x, y);
    if (!at) return std::nullopt;
    const auto reach = edge::fixed_from(tolerance);
    return simulation.resolve_structure_site(engineer, structure_type, at->x, at->y, reach ? *reach : Fixed::zero());
}

inline bool queue_road(Simulation& simulation, EntityId engineer, FactionId side,
                       double start_x, double start_y, double end_x, double end_y) {
    const auto from = order_place(start_x, start_y), to = order_place(end_x, end_y);
    return from && to && simulation.issue_queue_road_command(engineer, side, from->x, from->y, to->x, to->y) == 1;
}

inline bool destroy_site(Simulation& simulation, EntityId entity, FactionId side, double x, double y) {
    const auto at = order_place(x, y);
    return at && simulation.issue_destroy_site_command(entity, side, at->x, at->y) == 1;
}

// The refusals answer with why not, or "" when the order can be given.
inline std::string reinforcement_zone_refusal(const Simulation& simulation, FactionId side, double x, double y) {
    const auto at = order_place(x, y);
    return at ? simulation.reinforcement_zone_refusal(side, at->x, at->y) : std::string("SELECT A FRIENDLY AIRFIELD");
}

inline bool select_reinforcement_zone(Simulation& simulation, FactionId side, double x, double y) {
    const auto at = order_place(x, y);
    return at && simulation.issue_reinforcement_zone_command(side, at->x, at->y) == 1;
}

inline std::string paradrop_refusal(const Simulation& simulation, FactionId side, UnitType type, double x, double y, int count) {
    const auto at = order_place(x, y);
    return at ? simulation.paradrop_refusal(side, type, at->x, at->y, count) : std::string("NO DROP ZONE THERE");
}

inline std::size_t issue_paradrop(Simulation& simulation, FactionId side, UnitType type, double x, double y, int count) {
    const auto at = order_place(x, y);
    return at ? simulation.issue_paradrop_command(side, type, at->x, at->y, count) : 0;
}

// Calls that change the world at once, which only the engine's test scripts use.
inline void move_formation(Simulation& simulation, const std::vector<EntityId>& ids, double x, double y, double spacing) {
    const auto at = order_place(x, y);
    const auto apart = order_metres(spacing);
    if (at && apart) simulation.move_units_formation(ids, at->x, at->y, *apart);
}

inline EntityId create_unit(Simulation& simulation, double x, double y) {
    const auto at = order_place(x, y);
    return at ? simulation.create_unit(at->x, at->y).id : Entity{}.id;
}

inline EntityId create_faction_base(Simulation& simulation, FactionId side, double x, double y) {
    const auto at = order_place(x, y);
    return at ? simulation.create_faction_base(side, at->x, at->y) : INVALID_ENTITY;
}

inline int create_unit_with_type(Simulation& simulation, double x, double y, UnitType type, FactionId side) {
    const auto at = order_place(x, y);
    return at ? simulation.create_unit_with_type(at->x, at->y, type, side) : -1;
}

}  // namespace rts::bridge
