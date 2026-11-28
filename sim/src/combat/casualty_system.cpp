#include "combat/casualty_system.hpp"


namespace rts::combat {

void casualty_system(const units::UnitRemovalWorld& w) {
    const auto entities = w.entities.get_entities();
    for (auto id : entities) {
        const auto* health = w.components.get_component<Health>(id);
        if (health && (health->is_dead || health->current <= Amount::zero())) units::destroy_unit(w, id);
    }
}

}  // namespace rts::combat
