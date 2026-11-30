#include "combat/combat_system.hpp"

#include "ecs/components/faction.hpp"
#include "ecs/components/weapon.hpp"

namespace rts::combat {

void combat_system(const CombatSystemWorld& w) {
    if (!w.sight.active) {
        for (auto& observers : w.observers.by_side) observers.clear();
        for (const auto id : w.entities.get_entities()) {
            const auto* owner = w.components.get_component<Faction>(id);
            const auto* health = w.components.get_component<Health>(id);
            const auto* sensor = w.components.get_component<UnitData>(id);
            const auto* weapon = w.components.get_component<Weapon>(id);
            const auto* position = w.components.get_component<Position>(id);
            if (!owner || !health || health->is_dead || health->current <= Amount::zero() || !position ||
                (!sensor && !weapon)) continue;
            const size_t index = static_cast<size_t>(owner->faction_id);
            if (index < w.observers.by_side.size()) w.observers.by_side[index].push_back(id);
        }
        w.observers.active = true;
    }
    const CombatPass pass{w.sight.active ? &w.view : nullptr, &w.events};
    resolve_fire(w.spatial, w.components, w.shells, w.targets, pass);
    shell_system(w.shells, w.spatial, w.components, pass.report);
    w.observers.active = false;
}

}  // namespace rts::combat
