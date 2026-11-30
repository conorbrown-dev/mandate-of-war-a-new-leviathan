#include "logistics/flight_orders.hpp"

#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/factions.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::air {

// Whether an aircraft with nothing to do circles where it is.
bool orbit_eligible(const ComponentManager& components, EntityId entity) {
    const auto* aircraft = components.get_component<Aircraft>(entity);
    return aircraft && aircraft->status == Aircraft::Status::AIRBORNE &&
           aircraft->type == Aircraft::Type::CONVENTIONAL &&
           aircraft->mission != Aircraft::Mission::RECON &&
           !components.get_component<FerryFlight>(entity) && !components.get_component<MoveQueue>(entity);
}

// A player order takes a recon plane off its flight plan and under normal
// aircraft rules (endurance, return to an airfield, orbiting when idle).
void release_recon_flight(ComponentManager& components, EntityId entity) {
    if (!components.get_component<ReconFlight>(entity)) return;
    components.remove_component<ReconFlight>(entity);
    const auto* data = components.get_component<UnitData>(entity);
    auto* aircraft = components.get_component<Aircraft>(entity);
    if (!data || !aircraft) return;
    const auto prototype = get_unit_prototypes().find(static_cast<UnitType>(data->unit_type));
    if (prototype == get_unit_prototypes().end()) return;
    // The flight plan waived the plane's limits. Under orders it has its own:
    // a fresh airborne clock and the fuel rates from its unit data.
    aircraft->mission = Aircraft::Mission::PATROL;
    aircraft->airborne_ticks = 0;
    aircraft->max_airborne_ticks = prototype->second.max_airborne_ticks;
    aircraft->fuel_consumption_rate = prototype->second.energy_consumption_rate;
    aircraft->material_consumption_rate = prototype->second.material_consumption_rate;
}

bool begin_airfield_return(const movement::MovementWorld& w, EntityId entity) {
    const auto* aircraft = w.components.get_component<Aircraft>(entity);
    const auto* owner = w.components.get_component<Faction>(entity);
    const auto* position = w.components.get_component<Position>(entity);
    Fixed ax, ay;
    if (!aircraft || !owner || !position || aircraft->status != Aircraft::Status::AIRBORNE ||
        aircraft->type != Aircraft::Type::CONVENTIONAL ||
        !movement::nearest_friendly_airfield(w.territory, owner->faction_id, position->x, position->y, ax, ay)) return false;
    w.components.remove_component<PatrolOrder>(entity);
    w.components.remove_component<MoveQueue>(entity);
    w.components.add_component(entity, FerryFlight{false, true});
    movement::move_unit(w, entity, ax, ay);
    return true;
}

void launch_if_parked(const movement::MovementWorld& w, EntityId entity) {
    auto* aircraft = w.components.get_component<Aircraft>(entity);
    if (!aircraft || aircraft->status != Aircraft::Status::ON_GROUND) return;
    if (aircraft->type == Aircraft::Type::VTOL) air::launch_vtol(w.components, entity);
    else air::queue_aircraft_for_takeoff(w.logistics, entity,
             air::find_nearest_aircraft_recovery_facility(w.logistics, aircraft->x, aircraft->y, entity));
}

void retask_recon_flight(const movement::MovementWorld& w, EntityId plane, Fixed x, Fixed y) {
    ReconFlight& flight = *w.components.get_component<ReconFlight>(plane);
    flight.x = mow::sim::clamp(x, w.grids.ground.west_centre(), w.grids.ground.east_centre());
    flight.y = mow::sim::clamp(y, w.grids.ground.north_centre(), w.grids.ground.south_centre());
    flight.on_station = false;
    flight.leg = 0;
    movement::move_unit(w, plane, flight.x, flight.y);
}

}  // namespace rts::air
