#include "environment/port_repair_system.hpp"

#include "data/balance_rules.hpp"
#include "ecs/components/faction.hpp"
#include "simulation/motion_math.hpp"
#include "spatial/spatial_grid.hpp"
#include "units/unit_roster.hpp"

namespace rts::environment {

void port_repair_system(const PortRepairWorld& w) {
    if (!w.ports.active()) return;
    for (const auto& [id, held] : w.ports.ports()) {
        if (held.owner < 0 || held.hp >= balance_rules().ports.max_health) continue;
        int engineers = 0;
        for (const auto unit : w.components.view<Position, Faction, GroundSteering>(w.entities.get_entities())) {
            const auto* position = w.components.get_component<Position>(unit);
            const auto* faction = w.components.get_component<Faction>(unit);
            const auto* health = w.components.get_component<Health>(unit);
            if (!position || !faction || static_cast<int>(faction->faction_id) != held.owner || (health && health->is_dead) ||
                !units::is_construction_unit(w.components, unit)) continue;
            if (motion::within(position->x - held.x, position->y - held.y, balance_rules().ports.capture_radius)) ++engineers;
        }
        if (engineers == 0) continue;
        Port* port = w.ports.mutable_port(id);
        const Amount repaired = mow::sim::min(balance_rules().ports.max_health - port->hp, mow::sim::per_tick(balance_rules().ports.repair_per_second) * engineers);
        if (repaired <= Amount::zero() || !construction::deduct_faction_resources(w.production, static_cast<FactionId>(port->owner), mow::sim::product(repaired, balance_rules().ports.repair_material_per_health), Amount::zero())) continue;
        port->hp = mow::sim::min(balance_rules().ports.max_health, port->hp + repaired);
        // A standing port's hit points live on its facility; repair mends that.
        if (port->entity != INVALID_ENTITY) {
            if (auto* facility = w.components.get_component<Health>(port->entity))
                facility->current = mow::sim::min(balance_rules().ports.max_health, facility->current + repaired);
        }
        if (port->destroyed && port->hp >= balance_rules().ports.service_health) port->destroyed = false;
    }
}

}  // namespace rts::environment
