#pragma once

// THE BRIDGE'S DEBUG SEAM: the only writes a host makes to a world that are neither commands nor
// set-up through WorldSetup. They change one machine's world at once, a replay does not contain
// them, and each caller must first know that this run is allowed them: in the extension every
// user of debug_world() is a DEBUG method, whose first line is its debug_allowed() guard
// (debug_mode.hpp; off unless the run asked, and refused in a network match). The only other users
// are the netplay tool's deliberate fault (--tamper-at) and the tests. tools/check_host_access.py
// (CTest host_write_access) and tools/check_bridge_methods.py hold both rules.

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "bridge/arguments.hpp"
#include "bridge/orders.hpp"

namespace rts {

struct SimulationDebugAccess {
    Simulation& simulation;

    void configure_world_size(Fixed width, Fixed height) const { simulation.configure_world_size(width, height); }
    void block_civilian_area(Fixed x, Fixed y, Fixed radius) const { simulation.block_civilian_area(x, y, radius); }
    void enable_ai(bool enabled) const { simulation.enable_ai(enabled); }
    Entity create_unit(Fixed x, Fixed y) const { return simulation.create_unit(x, y); }
    EntityId create_faction_base(FactionId side, Fixed x, Fixed y) const {
        return simulation.create_faction_base(side, x, y);
    }
    int create_unit_with_type(Fixed x, Fixed y, UnitType type, FactionId side) const {
        return simulation.create_unit_with_type(x, y, type, side);
    }
    void destroy_unit(EntityId entity) const { simulation.destroy_unit(entity); }
    bool apply_damage(EntityId entity, Amount damage) const { return simulation.apply_damage(entity, damage); }
    void move_units_formation(const std::vector<EntityId>& ids, Fixed x, Fixed y, Fixed spacing) const {
        simulation.move_units_formation(ids, x, y, spacing);
    }
    bool begin_control_point_battle(const std::vector<ControlPointDefinition>& points, FactionId player,
                                    FactionId enemy, uint32_t hold_ticks) const {
        return simulation.begin_control_point_battle(points, player, enemy, hold_ticks);
    }
    void set_reinforcement_resources(FactionId side, Amount material, Amount energy) const {
        simulation.set_reinforcement_resources(side, material, energy);
    }
    bool configure_key_site_victory(const std::vector<EntityId>& sites, int required, uint32_t hold_ticks) const {
        return simulation.configure_key_site_victory(sites, required, hold_ticks);
    }
    bool set_landing_zone(FactionId side, Fixed x, Fixed y) const { return simulation.set_landing_zone(side, x, y); }
    bool assign_material_site(EntityId site, FactionId holder) const {
        return simulation.assign_material_site(site, holder);
    }
    bool assign_fuel_depot(EntityId depot, FactionId holder) const { return simulation.assign_fuel_depot(depot, holder); }
};

}  // namespace rts

namespace rts::bridge {

inline SimulationDebugAccess debug_world(Simulation& simulation) { return {simulation}; }

// Sizes the theatre. False, and nothing changes, for a side under a metre or not a number.
inline bool configure_world_size(SimulationDebugAccess world, double width, double height) {
    const float across = static_cast<float>(width), down = static_cast<float>(height);
    const auto fixed_across = edge::fixed_from(across), fixed_down = edge::fixed_from(down);
    if (!fixed_across || !fixed_down || across < 1.0f || down < 1.0f) return false;
    world.configure_world_size(*fixed_across, *fixed_down);
    return true;
}

// Closes the ground around a civilian building. The radius is rounded up, and one below nothing is
// refused before that rounding (which would make a very small one nothing, and close a cell).
inline bool block_civilian_area(SimulationDebugAccess world, double x, double y, double radius) {
    const float reach = static_cast<float>(radius);
    const auto at_x = edge::fixed_floor_from(static_cast<float>(x)), at_y = edge::fixed_floor_from(static_cast<float>(y));
    const auto fixed_reach = edge::fixed_ceil_from(reach);
    if (!at_x || !at_y || !fixed_reach || reach < 0.0f) return false;
    world.block_civilian_area(*at_x, *at_y, *fixed_reach);
    return true;
}

// Calls that change the world at once, which only the engine's test scripts use.
inline void move_formation(SimulationDebugAccess world, const std::vector<EntityId>& ids, double x, double y, double spacing) {
    const auto at = order_place(x, y);
    const auto apart = order_metres(spacing);
    if (at && apart) world.move_units_formation(ids, at->x, at->y, *apart);
}

inline EntityId create_unit(SimulationDebugAccess world, double x, double y) {
    const auto at = order_place(x, y);
    return at ? world.create_unit(at->x, at->y).id : Entity{}.id;
}

inline EntityId create_faction_base(SimulationDebugAccess world, FactionId side, double x, double y) {
    const auto at = order_place(x, y);
    return at ? world.create_faction_base(side, at->x, at->y) : INVALID_ENTITY;
}

inline int create_unit_with_type(SimulationDebugAccess world, double x, double y, UnitType type, FactionId side) {
    const auto at = order_place(x, y);
    return at ? world.create_unit_with_type(at->x, at->y, type, side) : -1;
}

}  // namespace rts::bridge
