#include "environment/port_facility_system.hpp"

#include "data/balance_rules.hpp"
#include "ecs/components/faction.hpp"

namespace rts::environment {

void port_facility_system(const PortFacilityWorld& w) {
    if (!w.ports.active()) return;
    for (const auto& [id, held] : w.ports.ports()) {
        Port* port = w.ports.mutable_port(id);
        const bool alive = port->entity != INVALID_ENTITY && w.entities.is_alive(port->entity);
        if (port->destroyed) {
            // Rubble has no facility, whatever its hit points were a moment ago.
            if (alive) units::destroy_unit(w.removal, port->entity);
            port->entity = INVALID_ENTITY;
            continue;
        }
        if (alive) {
            const auto* health = w.components.get_component<Health>(port->entity);
            if (health) port->hp = mow::sim::clamp(health->current, Amount::zero(), balance_rules().ports.max_health);
            if (!health || health->is_dead || health->current <= Amount::zero()) {
                port->hp = Amount::zero();
                port->destroyed = true;
                units::destroy_unit(w.removal, port->entity);
                port->entity = INVALID_ENTITY;
                continue;
            }
        } else if (port->entity != INVALID_ENTITY) {
            // The facility was removed elsewhere: it was destroyed.
            port->hp = Amount::zero();
            port->destroyed = true;
            port->entity = INVALID_ENTITY;
        }
        const bool should_stand = port->owner >= 0 && !port->destroyed;
        if (!should_stand) {
            if (port->entity != INVALID_ENTITY) {
                units::destroy_unit(w.removal, port->entity);
                port->entity = INVALID_ENTITY;
            }
            continue;
        }
        if (port->entity == INVALID_ENTITY) {
            const Entity facility = w.entities.create_entity();
            const Fixed quay_x = port->x, quay_y = port->y;
            w.components.add_component(facility.id, Position{quay_x, quay_y,
                                                                    w.terrain.height_at(quay_x, quay_y)});
            w.components.add_component(facility.id, Health{port->hp, balance_rules().ports.max_health});
            w.components.add_component(facility.id, Faction{static_cast<FactionId>(port->owner)});
            w.components.add_component(facility.id, PortFacility{id});
            w.spatial.insert(facility.id, quay_x, quay_y);
            port->entity = facility.id;
        } else {
            // Capture changes the faction the facility belongs to.
            if (auto* faction = w.components.get_component<Faction>(port->entity)) {
                faction->faction_id = static_cast<FactionId>(port->owner);
            }
            if (auto* health = w.components.get_component<Health>(port->entity)) health->max = balance_rules().ports.max_health;
        }
    }
}

}  // namespace rts::environment
