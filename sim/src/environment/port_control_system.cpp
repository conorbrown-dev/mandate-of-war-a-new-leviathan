#include "environment/port_control_system.hpp"

#include <vector>

#include "ecs/components/faction.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::environment {

void port_control_system(PortNetwork& ports, const ComponentManager& components, const EntityManager& alive) {
    if (!ports.active()) return;
    std::vector<PortPresence> presence;
    const auto entities = components.entities_with<Position, Faction, GroundSteering>(alive.get_entities());
    presence.reserve(entities.size());
    for (const auto entity : entities) {
        const auto* position = components.get_component<Position>(entity);
        const auto* faction = components.get_component<Faction>(entity);
        const auto* health = components.get_component<Health>(entity);
        if (position && faction && (!health || !health->is_dead)) {
            presence.push_back({static_cast<int>(faction->faction_id), position->x, position->y});
        }
    }
    ports.update(presence);
}

}  // namespace rts::environment
