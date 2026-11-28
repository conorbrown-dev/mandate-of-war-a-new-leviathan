#include "logistics/aircraft_crash_system.hpp"

#include <vector>

#include "ecs/components/aircraft.hpp"

namespace rts::air {

void aircraft_crash_system(const units::UnitRemovalWorld& w) {
    const auto aircraft = w.components.entities_with<Aircraft>(w.entities.get_entities());
    std::vector<EntityId> crashed;
    for (EntityId entity_id : aircraft) {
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
