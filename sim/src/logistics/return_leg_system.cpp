#include "logistics/return_leg_system.hpp"

#include "ecs/components/aircraft.hpp"
#include "ecs/components/recovery_facility.hpp"
#include "simulation/legacy_float.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/number_types.hpp"
#include "spatial/spatial_grid.hpp"
#include "units/unit_roster.hpp"

namespace rts::air {

void return_leg_system(const ReturnLegWorld& w) {
    const auto aircraft = w.components.entities_with<Aircraft>(w.entities.get_entities());
    // Return orders transfer motion to recovery guidance until touchdown.
    for (auto id : aircraft) {
        auto* plane=w.components.get_component<Aircraft>(id);
        if (!plane || plane->status != Aircraft::Status::RETURNING) continue;
        const auto* facility=w.components.get_component<RecoveryFacility>(plane->target_base);
        if (!facility || units::is_dead(w.components, plane->target_base)) continue;
        // KEPT AT SINGLE PRECISION: the leg home decides the tick the plane is near enough to
        // land. In Fixed, a return the logistics tests pin lands a tick later.
        const Fixed home_x = legacy::held(facility->x), home_y = legacy::held(facility->y);
        const Fixed dx = legacy::held(home_x - plane->x), dy = legacy::held(home_y - plane->y);
        const auto distance = legacy::Single::from_fixed(motion::length(home_x - plane->x, home_y - plane->y));
        const auto pace = legacy::Single::from_fixed(plane->cruise_speed) *
                          legacy::Single::from_int(mow::sim::kTickMilliseconds) / legacy::Single::from_int(1000);
        const auto step = pace < distance ? pace : distance;
        if (distance > legacy::Single() && step > legacy::Single()) {
            plane->x = (legacy::Single::from_fixed(plane->x) + legacy::Single::from_fixed(dx) / distance * step).to_fixed();
            plane->y = (legacy::Single::from_fixed(plane->y) + legacy::Single::from_fixed(dy) / distance * step).to_fixed();
        }
        w.logistics.queue_aircraft_for_landing(id,plane->target_base);
    }
}

}  // namespace rts::air
