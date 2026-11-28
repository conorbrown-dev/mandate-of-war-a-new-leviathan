#include "movement/unit_orders.hpp"

#include "data/balance_rules.hpp"
#include "ecs/components/faction.hpp"
#include "simulation/motion_math.hpp"

namespace rts::movement {

void patrol_unit(const MovementWorld& w, CombatManager& combat, EntityId entity, Fixed x, Fixed y) {
    const auto* position = w.components.get_component<Position>(entity);
    if (!position) return;
    stop_unit(combat, w.components, entity);
    w.components.add_component(entity, PatrolOrder{*position, {x, y, position->z}, false});
    move_unit(w, entity, x, y);
}

void defend_area(const DefendOrderWorld& w, EntityId entity, Fixed spot_x, Fixed spot_y) {
    ComponentManager& components = w.movement.components;
    stop_unit(w.combat, components, entity);
    FactionId faction = FactionId::ELITE_PRECISION;
    const auto* faction_comp = components.get_component<Faction>(entity);
    if (faction_comp) faction = faction_comp->faction_id;
    const EntityId nearest_enemy = fog::find_nearest_visible_enemy(w.sight, faction, spot_x, spot_y,
                                                                   balance_rules().orders.defend_search_radius);
    if (nearest_enemy == 0) {
        move_unit(w.movement, entity, spot_x, spot_y);
        return;
    }
    const auto* enemy_pos = components.get_component<Position>(nearest_enemy);
    if (!enemy_pos) return;
    const Fixed dx = enemy_pos->x - spot_x, dy = enemy_pos->y - spot_y;
    const Fixed dist = motion::length(dx, dy);
    if (dist > Fixed::zero()) {
        // A little way from the spot, toward the enemy.
        const Fixed stand = balance_rules().orders.defend_stand_distance;
        move_unit(w.movement, entity, spot_x + dx * stand / dist, spot_y + dy * stand / dist);
    }
}

}  // namespace rts::movement
