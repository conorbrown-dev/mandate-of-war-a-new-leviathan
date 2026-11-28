#include "territory/control_point_system.hpp"

#include <vector>

#include "ecs/components/faction.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::territory {

void control_point_system(ControlPointBattle& battle, const ComponentManager& components, const EntityManager& alive) {
    if (battle.active()) {
        std::vector<ControlPointUnitPresence> unit_presence;
        const auto entities = components.entities_with<Position, Faction, GroundSteering>(alive.get_entities());
        unit_presence.reserve(entities.size());
        for (const auto entity : entities) {
            const auto* position = components.get_component<Position>(entity);
            const auto* faction = components.get_component<Faction>(entity);
            const auto* health = components.get_component<Health>(entity);
            if (position && faction && (!health || !health->is_dead)) {
                unit_presence.push_back({faction->faction_id, position->x, position->y});
            }
        }
        battle.update(unit_presence);
    }
}

}  // namespace rts::territory
