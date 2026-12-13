#include "logistics/vtol_return.hpp"

#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/recovery_facility.hpp"
#include "logistics/facility_lookup.hpp"
#include "logistics/flight_deck_orders.hpp"
#include "movement/movement_orders.hpp"
#include "simulation/motion_math.hpp"
#include "spatial/spatial_grid.hpp"
#include "units/unit_roster.hpp"

namespace rts::air {

bool vtol_recovery_point(const VtolReturnWorld& w, EntityId vtol, VtolRecoveryPoint& point) {
    const ComponentManager& components = w.logistics.components;
    const auto* aircraft = components.get_component<Aircraft>(vtol);
    const auto* owner = components.get_component<Faction>(vtol);
    if (!aircraft || !owner) return false;

    bool found = false;
    Fixed airfield_x{}, airfield_y{};
    if (movement::nearest_friendly_airfield(w.territory, owner->faction_id, aircraft->x, aircraft->y,
                                            airfield_x, airfield_y)) {
        point = {airfield_x, airfield_y, INVALID_ENTITY};
        found = true;
    }
    const EntityId facility_id =
        find_nearest_aircraft_recovery_facility(w.logistics, aircraft->x, aircraft->y, vtol);
    if (const auto* facility = components.get_component<RecoveryFacility>(facility_id)) {
        // A tie goes to the recovery facility.
        if (!found || !motion::squared_less(point.x - aircraft->x, point.y - aircraft->y,
                                            facility->x - aircraft->x, facility->y - aircraft->y)) {
            point = {facility->x, facility->y, facility_id};
        }
        found = true;
    }
    if (found) return true;

    // No airfield anywhere: beside its command post, clear of the building.
    constexpr Fixed kCommandPostPadOffset = Fixed::from_int(15);
    const EntityId post = construction::faction_line(w.production, owner->faction_id);
    const auto* position = components.get_component<Position>(post);
    if (!position || units::is_dead(components, post)) return false;
    point = {position->x + kCommandPostPadOffset, position->y, INVALID_ENTITY};
    return true;
}

void fly_vtol_home(const VtolReturnWorld& w, const Terrain& terrain, EntityId vtol) {
    ComponentManager& components = w.logistics.components;
    auto* aircraft = components.get_component<Aircraft>(vtol);
    auto* position = components.get_component<Position>(vtol);
    if (!aircraft || !position) return;
    VtolRecoveryPoint point;
    if (!vtol_recovery_point(w, vtol, point)) {
        abandon_vtol_return(components, vtol);
        return;
    }
    aircraft->target_base = point.facility;

    const Fixed dx = point.x - aircraft->x;
    const Fixed dy = point.y - aircraft->y;
    const Fixed distance = motion::length(dx, dy);
    const Fixed speed = aircraft->cruise_speed;
    const Fixed step = motion::per_tick(speed);
    auto* velocity = components.get_component<Velocity>(vtol);
    if (distance > step) {
        aircraft->x += dx * step / distance;
        aircraft->y += dy * step / distance;
        // The velocity gives the aircraft its heading, and lets fire control lead it.
        if (velocity) *velocity = {dx * speed / distance, dy * speed / distance, Fixed::zero()};
        return;
    }

    if (!land_vtol(w.logistics, vtol, point.facility)) return;
    aircraft->x = point.x;
    aircraft->y = point.y;
    aircraft->airborne_ticks = 0;
    if (aircraft->status == Aircraft::Status::ON_GROUND) {
        aircraft->fuel = aircraft->max_fuel;
        aircraft->material = aircraft->max_material;
        aircraft->ammunition = aircraft->max_ammunition;
    }
    position->z = terrain.height_at(point.x, point.y);
    if (velocity) *velocity = Velocity{};
}

}  // namespace rts::air
