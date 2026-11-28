#include "production/requisition_order.hpp"

#include "ecs/components/faction.hpp"

namespace rts::construction {

void requisition_unit(const ComponentManager& components, ProductionManager& production, EntityId entity,
                      Fixed x, Fixed y, UnitType type) {
    const auto* faction = components.get_component<Faction>(entity);
    if (!faction) return;
    const auto line = production.faction_line(faction->faction_id);
    if (line == INVALID_ENTITY) return;
    production.queue_requisition(line, faction->faction_id, type, x, y);
}

}  // namespace rts::construction
