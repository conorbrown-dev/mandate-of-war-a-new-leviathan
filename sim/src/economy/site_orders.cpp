#include "economy/site_orders.hpp"

#include "data/balance_rules.hpp"
#include "ecs/components/faction.hpp"
#include "simulation/motion_math.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::economy {

// Sends a unit to take a depot or a Materials site; it changes hands when the unit arrives.
void harvest_resource(const HarvestOrderWorld& w, EntityId entity, Fixed at_x, Fixed at_y) {
    if (const EntityId depot = economy::fuel_depot_at(w.production, at_x, at_y); depot != INVALID_ENTITY) {
        // A depot changes hands when a unit reaches it, not when one is ordered to.
        std::erase_if(w.fuel.captures, [entity](const FuelCapture& capture) { return capture.unit == entity; });
        std::erase_if(w.sites.captures, [entity](const SiteCapture& capture) { return capture.unit == entity; });
        if (w.components.get_component<Faction>(entity)) {
            const auto& node = w.production.resource_nodes.at(depot);
            w.fuel.captures.push_back({entity, depot});
            movement::move_unit(w.movement, entity, node.x, node.y);
        }
        return;
    }
    EntityId extractor_id, node_id;
    if (!economy::find_or_create_extractor(w.production, at_x, at_y, extractor_id, node_id)) {
        return;
    }
    const auto* faction = w.components.get_component<Faction>(entity);
    if (!faction || construction::faction_line(w.production, faction->faction_id) == INVALID_ENTITY) return;
    if (w.production.extractors.find(extractor_id) == w.production.extractors.end()) return;
    // A field facility is a territorial objective. It changes hands when the
    // unit reaches it (update_site_captures), and a redirected unit gives up.
    std::erase_if(w.fuel.captures, [entity](const FuelCapture& capture) { return capture.unit == entity; });
    std::erase_if(w.sites.captures, [entity](const SiteCapture& capture) { return capture.unit == entity; });
    w.sites.captures.push_back({entity, node_id, extractor_id});
    movement::move_unit(w.movement, entity, at_x, at_y);
}

bool destroy_resource_site(ProductionState& production, const ComponentManager& components, EntityId entity,
                           Fixed at_x, Fixed at_y) {
    if (!components.get_component<Faction>(entity)) return false;
    if (const EntityId depot = economy::fuel_depot_at(production, at_x, at_y); depot != INVALID_ENTITY) {
        const auto* position = components.get_component<Position>(entity);
        const auto& node = production.resource_nodes.at(depot);
        if (!position || !motion::within(node.x - position->x, node.y - position->y,
                                         balance_rules().fuel.depot_capture_radius)) {
            return false;
        }
    }
    return economy::remove_resource_site(production, at_x, at_y);
}

// Scenario set-up: a depot that starts the match in a side's hands.
bool assign_fuel_depot(ProductionState& production, EntityId depot, FactionId holder) {
    const auto node = production.resource_nodes.find(depot);
    const EntityId storage = construction::faction_storage(production, holder);
    if (node == production.resource_nodes.end() || storage == INVALID_ENTITY ||
        node->second.type != ResourceNode::Type::ENERGY) return false;
    economy::connect_depot(production, depot, storage, false);
    return true;
}

// Scenario set-up: a Materials site that starts the match in a side's hands.
bool assign_material_site(ProductionState& production, EntityId site, FactionId holder) {
    const auto node = production.resource_nodes.find(site);
    const EntityId line = construction::faction_line(production, holder);
    if (node == production.resource_nodes.end() || line == INVALID_ENTITY ||
        node->second.type == ResourceNode::Type::ENERGY) return false;
    EntityId extractor_id = INVALID_ENTITY;
    EntityId node_id = INVALID_ENTITY;
    if (!economy::find_or_create_extractor(production, node->second.x, node->second.y, extractor_id, node_id) || node_id != site) return false;
    production.extractors.at(extractor_id).storage_id = line;
    return true;
}

}  // namespace rts::economy
