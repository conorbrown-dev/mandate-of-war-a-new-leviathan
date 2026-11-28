#include "units/unit_removal.hpp"

#include "ecs/components/faction.hpp"

namespace rts::units {

void destroy_unit(const UnitRemovalWorld& w, EntityId entity) {
    w.orders.ferry_flights.erase(entity);
    w.orders.air_orbits.erase(entity);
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
    w.combat.unregister_entity(entity);
    w.orders.move_targets.erase(entity);
    w.orders.queued_moves.erase(entity);
    w.orders.patrol_orders.erase(entity);
    w.logistics.archive_intelligence(entity);
    w.logistics.remove_aircraft(entity);
    w.components.remove_entity(entity);
    w.spatial.remove(entity);
}

}  // namespace rts::units
