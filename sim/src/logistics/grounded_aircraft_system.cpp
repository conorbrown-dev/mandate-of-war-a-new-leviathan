#include "logistics/grounded_aircraft_system.hpp"

#include "ecs/components/aircraft.hpp"

namespace rts::air {

void grounded_aircraft_system(ComponentManager& components, const EntityManager& alive, SpatialGrid& spatial) {
    for (const auto id : components.view<Aircraft>(alive.get_entities())) {
        auto* plane = components.get_component<Aircraft>(id);
        auto* position = components.get_component<Position>(id);
        if (plane && position && plane->status != Aircraft::Status::AIRBORNE) {
            position->x = plane->x; position->y = plane->y;
            spatial.update(id, position->x, position->y);
        }
    }

}

}  // namespace rts::air
