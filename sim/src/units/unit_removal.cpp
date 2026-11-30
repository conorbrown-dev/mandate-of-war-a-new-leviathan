#include "units/unit_removal.hpp"

#include "ecs/components/faction.hpp"

namespace rts::units {

void destroy_unit(const UnitRemovalWorld& w, EntityId entity) {
    w.components.remove_component<FerryFlight>(entity);
    w.components.remove_component<AirOrbit>(entity);
    if (!w.entities.destroy_entity(Entity(entity))) {
        return;
    }
    const auto* dead_health = w.components.get_component<Health>(entity);
    if (dead_health && (dead_health->is_dead || dead_health->current <= Amount::zero()))
        presentation::record_combat_event(w.events, CombatEventKind::DESTROYED, entity);
    auto& production = w.production;
    production.production_lines().erase(entity);
    for (auto& [id, extractor] : production.extractors())
        if (extractor.storage_id == entity) extractor.active = false;
    combat::release_fire_orders(w.components, entity);
    w.components.remove_component<MoveTarget>(entity);
    w.components.remove_component<MoveQueue>(entity);
    w.components.remove_component<PatrolOrder>(entity);
    air::archive_intelligence(w.logistics, entity);
    air::remove_aircraft(w.logistics, entity);
    w.components.remove_entity(entity);
    w.spatial.remove(entity);
}

}  // namespace rts::units
