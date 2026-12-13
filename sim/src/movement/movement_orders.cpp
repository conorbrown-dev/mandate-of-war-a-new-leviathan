#include "territory/installations.hpp"
#include "movement/movement_orders.hpp"

#include <algorithm>

#include "data/balance_rules.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/naval_vessel.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/movement_tuning.hpp"
#include "simulation/number_types.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::movement {

const Pathfinding& navigation_for(const ComponentManager& components, const NavigationGrids& grids,
                                  EntityId entity) {
    if (components.get_component<Aircraft>(entity)) return grids.air;
    if (components.get_component<NavalVessel>(entity)) return grids.naval;
    return grids.ground;
}

bool nearest_friendly_airfield(const TerritoryState& territory, FactionId faction, Fixed x, Fixed y,
                               Fixed& ax, Fixed& ay) {
    return territory::active_installation_position_near(territory, 
        faction, InstallationType::AIRFIELD, x, y, std::nullopt, ax, ay);
}

bool assign_move_target(const MovementWorld& w, EntityId entity, Fixed x, Fixed y, Fixed route_x, Fixed route_y) {
    auto& navigation = navigation_for(w.components, w.grids, entity);
    auto* position = w.components.get_component<Position>(entity);
    auto* velocity = w.components.get_component<Velocity>(entity);
    if (!position || !velocity ||
        !navigation.is_walkable(navigation.to_grid_x(x), navigation.to_grid_y(y)) ||
        !navigation.is_walkable(navigation.to_grid_x(route_x), navigation.to_grid_y(route_y))) {
        return false;
    }

    air::abandon_vtol_return(w.components, entity);
    if(auto* aircraft=w.components.get_component<Aircraft>(entity);
       aircraft && aircraft->status==Aircraft::Status::ON_GROUND) {
        if(aircraft->type==Aircraft::Type::VTOL) air::launch_vtol(w.logistics, entity);
        else air::queue_aircraft_for_takeoff(w.logistics, entity,
            air::find_nearest_aircraft_recovery_facility(w.logistics, aircraft->x,aircraft->y,entity));
    }
    if (auto* aircraft = w.components.get_component<Aircraft>(entity);
        aircraft && aircraft->status == Aircraft::Status::ON_GROUND && aircraft->type == Aircraft::Type::CONVENTIONAL) {
        // Parked on a strategic airfield: take off straight away.
        const auto* owner = w.components.get_component<Faction>(entity);
        Fixed ax, ay;
        if (owner && nearest_friendly_airfield(w.territory, owner->faction_id, position->x, position->y, ax, ay) &&
            motion::within(ax - position->x, ay - position->y, balance_rules().orders.takeoff_airfield_reach) &&
            aircraft->fuel > Amount::zero()) {
            aircraft->status = Aircraft::Status::AIRBORNE;
            aircraft->mission = Aircraft::Mission::PATROL;
        }
    }
    if (const auto* ferry = w.components.get_component<FerryFlight>(entity); ferry && ferry->landed)
        w.components.remove_component<FerryFlight>(entity);
    w.components.remove_component<AirOrbit>(entity);
    w.components.add_component(entity, MoveTarget{
        {x, y, position->z},
        {route_x, route_y, position->z}
    });
    // Any ordinary order ends a yield; the yield itself sets the flag after.
    if (auto* steering = w.components.get_component<GroundSteering>(entity)) steering->yielding = false;
    return true;
}

void move_unit(const MovementWorld& w, EntityId entity, Fixed x, Fixed y) {
    move_unit_with_route(w, entity, x, y, x, y);
}

void move_unit_with_route(const MovementWorld& w, EntityId entity, Fixed x, Fixed y, Fixed route_x, Fixed route_y) {
    w.components.remove_component<MoveQueue>(entity);
    assign_move_target(w, entity, x, y, route_x, route_y);
}

bool queue_unit_move_with_route(const MovementWorld& w, EntityId entity, Fixed x, Fixed y, Fixed route_x, Fixed route_y) {
    if (!w.components.get_component<MoveTarget>(entity)) {
        w.components.remove_component<MoveQueue>(entity);
        return assign_move_target(w, entity, x, y, route_x, route_y);
    }
    const auto& navigation = navigation_for(w.components, w.grids, entity);
    const auto* position = w.components.get_component<Position>(entity);
    if (!w.components.get_component<MoveQueue>(entity)) w.components.add_component(entity, MoveQueue{});
    auto& queue = w.components.get_component<MoveQueue>(entity)->legs;
    if (!position ||
        queue.size() + 1 >= kMaxMoveWaypoints ||
        !navigation.is_walkable(navigation.to_grid_x(x), navigation.to_grid_y(y)) ||
        !navigation.is_walkable(navigation.to_grid_x(route_x), navigation.to_grid_y(route_y))) {
        if (queue.empty()) w.components.remove_component<MoveQueue>(entity);
        return false;
    }
    queue.push_back({{x, y, position->z}, {route_x, route_y, position->z}});
    return true;
}

void move_units_formation(
    const MovementWorld& w,
    const std::vector<EntityId>& entities,
    Fixed center_x,
    Fixed center_y,
    Fixed spacing,
    bool queued) {
    if (entities.empty() || spacing < movement::tuning().minimum_formation_spacing) return;

    // The smallest square that holds everyone: the whole square root, rounded up.
    const int count = static_cast<int>(entities.size());
    int columns = static_cast<int>(mow::sim::isqrt_u64(static_cast<uint64_t>(count)));
    if (columns * columns < count) ++columns;
    const int rows = (count + columns - 1) / columns;
    Fixed effective_spacing = spacing;
    // Slots closer than a hull length would only be fought over by unit
    // separation, so ground formation slots leave a gap between hulls.
    if (entities.size() > 1) {
        for (const auto entity : entities) {
            if (const auto* steering = w.components.get_component<GroundSteering>(entity)) {
                effective_spacing = mow::sim::max(effective_spacing,
                    Fixed::from_int(2) * steering->footprint_radius * movement::tuning().formation_hull_spacing);
            }
        }
    }
    const Fixed min_x = w.grids.ground.west_centre(), max_x = w.grids.ground.east_centre();
    const Fixed min_y = w.grids.ground.north_centre(), max_y = w.grids.ground.south_centre();
    if (columns > 1) effective_spacing = mow::sim::min(effective_spacing, (max_x - min_x) / Fixed::from_int(columns - 1));
    if (rows > 1) effective_spacing = mow::sim::min(effective_spacing, (max_y - min_y) / Fixed::from_int(rows - 1));

    const Fixed half_width = Fixed::from_int(columns - 1) * effective_spacing / Fixed::from_int(2);
    const Fixed half_height = Fixed::from_int(rows - 1) * effective_spacing / Fixed::from_int(2);
    const Fixed route_x = mow::sim::clamp(center_x, min_x + half_width, max_x - half_width);
    const Fixed route_y = mow::sim::clamp(center_y, min_y + half_height, max_y - half_height);

    for (std::size_t index = 0; index < entities.size(); ++index) {
        const int row = static_cast<int>(index) / columns;
        const int column = static_cast<int>(index) % columns;
        const Fixed arrival_x = route_x + Fixed::from_int(column) * effective_spacing - half_width;
        const Fixed arrival_y = route_y + Fixed::from_int(row) * effective_spacing - half_height;
        if (queued) queue_unit_move_with_route(w, entities[index], arrival_x, arrival_y, route_x, route_y);
        else move_unit_with_route(w, entities[index], arrival_x, arrival_y, route_x, route_y);
    }
}

// Stops a unit at the end of its current leg and starts its next queued leg.
void complete_move(const MovementWorld& w, EntityId entity) {
    if (auto* vel = w.components.get_component<Velocity>(entity)) {
        vel->x = Fixed::zero();
        vel->y = Fixed::zero();
    }
    if (auto* steering = w.components.get_component<GroundSteering>(entity)) {
        steering->current_speed = Fixed::zero();
        if (steering->yielding) {
            // Stepping aside is not where the unit was sent: its settled goal,
            // which crowded arrival looks at, stays what it was.
            steering->yielding = false;
            steering->yield_ticks_left = 0;
            steering->yield_cooldown = static_cast<uint16_t>(movement::tuning().yield_cooldown_ticks);
        } else if (const auto* target = w.components.get_component<MoveTarget>(entity)) {
            steering->has_settled_goal = true;
            steering->settled_goal_x = target->arrival.x;
            steering->settled_goal_y = target->arrival.y;
        }
    }
    w.components.remove_component<MoveTarget>(entity);
    // Drive the next queued leg. A waypoint that is no longer
    // walkable is skipped rather than ending the queue.
    if (auto* queue = w.components.get_component<MoveQueue>(entity)) {
        while (!queue->legs.empty()) {
            const MoveTarget next = queue->legs.front();
            queue->legs.erase(queue->legs.begin());
            if (assign_move_target(w, entity, next.arrival.x, next.arrival.y,
                                   next.strategic_route.x, next.strategic_route.y)) break;
        }
        if (queue->legs.empty()) w.components.remove_component<MoveQueue>(entity);
    }
}

void stop_unit(ComponentManager& components, EntityId entity) {
    air::abandon_vtol_return(components, entity);
    components.remove_component<PatrolOrder>(entity);
    components.remove_component<MoveQueue>(entity);
    combat::release_fire_orders(components, entity);
    auto* vel = components.get_component<Velocity>(entity);
    if (vel) {
        *vel = Velocity{};
    }
    components.remove_component<MoveTarget>(entity);
}

// The way a unit faces: an aircraft on its approach as the approach has it, a ground unit as it
// is steered, anything else the way it is moving, and zero (east) if it is not.
mow::sim::Angle unit_heading(const ComponentManager& components, EntityId entity) {
    if (const auto* ferry = components.get_component<FerryFlight>(entity); ferry && ferry->approach && !ferry->leaving)
        return ferry->approach->pose.heading;
    if (const auto* steering = components.get_component<GroundSteering>(entity)) {
        return steering->heading;
    }
    // Moving means faster than 0.1 mm a second on either axis: 7 of the 65536ths or more.
    constexpr Fixed kStill = Fixed::from_raw(6);
    if (const auto* velocity = components.get_component<Velocity>(entity);
        velocity && (mow::sim::abs(velocity->x) > kStill || mow::sim::abs(velocity->y) > kStill)) {
        return mow::sim::atan2(velocity->x, velocity->y);
    }
    return mow::sim::Angle::zero();
}

}  // namespace rts::movement
