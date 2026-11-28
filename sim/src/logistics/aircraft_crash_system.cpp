#include "logistics/aircraft_crash_system.hpp"

#include <vector>

#include "ecs/components/aircraft.hpp"

namespace rts::air {

void aircraft_crash_system(const units::UnitRemovalWorld& w) {
    // The planes are ended after the walk: ending one changes the list being walked.
    std::vector<EntityId> crashed;
    for (const EntityId entity_id : w.components.view<Aircraft>(w.entities.get_entities())) {
        auto* aircraft_component = w.components.get_component<Aircraft>(entity_id);
        if (aircraft_component && aircraft_component->status == Aircraft::Status::CRASHED) {
            crashed.push_back(entity_id);
        }
    }
    for (EntityId entity_id : crashed) {
        units::destroy_unit(w, entity_id);
    }
}

}  // namespace rts::air
