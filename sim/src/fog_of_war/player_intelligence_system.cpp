#include "fog_of_war/player_intelligence_system.hpp"

#include <bit>

#include "ecs/components/faction.hpp"
#include "units/unit_roster.hpp"

namespace rts::fog {

namespace {
bool faction_of(const ComponentManager& components, EntityId entity, FactionId& faction) {
    const auto* found = components.get_component<Faction>(entity);
    if (!found) return false;
    faction = found->faction_id;
    return true;
}
Fixed position_x(const ComponentManager& components, EntityId entity) {
    const auto* position = components.get_component<Position>(entity);
    return position ? position->x : Fixed::zero();
}
Fixed position_y(const ComponentManager& components, EntityId entity) {
    const auto* position = components.get_component<Position>(entity);
    return position ? position->y : Fixed::zero();
}
}  // namespace

void player_intelligence_system(const air::LogisticsWorld& logistics, const SightView& view, uint8_t observers, uint32_t tick) {
    for (const EntityId id : view.entities.get_entities()) {
        FactionId faction;
        if (units::is_dead(view.components, id) || !faction_of(view.components, id, faction)) continue;
        const auto others = static_cast<uint8_t>(observers & ~(1u << static_cast<unsigned>(faction)));
        if (std::popcount(others) != 1) continue;
        const auto observer = static_cast<FactionId>(std::countr_zero(others));
        if (is_visible_to(view, observer, id)) {
            air::update_intelligence(logistics, id, position_x(view.components, id), position_y(view.components, id), tick, observer);
        } else if (air::find_intelligence(logistics, id) && air::find_intelligence(logistics, id)->currently_observed) {
            air::archive_intelligence(logistics, id);
        }
    }
}

}  // namespace rts::fog
