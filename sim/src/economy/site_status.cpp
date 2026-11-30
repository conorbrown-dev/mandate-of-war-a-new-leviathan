#include "economy/site_status.hpp"

#include <algorithm>

#include "ecs/components/faction.hpp"

namespace rts::economy {

std::vector<MaterialSiteStatus> material_sites(const ProductionState& production, const SiteState& held,
                                               const ComponentManager& components) {
    std::vector<MaterialSiteStatus> sites;
    for (const auto& [id, node] : production.resource_nodes) {
        if (node.type == ResourceNode::Type::ENERGY) continue;
        MaterialSiteStatus status{id, node.x, node.y};
        for (const auto& [extractor_id, extractor] : production.extractors) {
            (void)extractor_id;
            if (extractor.resource_node_id != id || extractor.storage_id == INVALID_ENTITY) continue;
            for (size_t faction = 0; faction < kSideCount; ++faction) {
                if (construction::faction_line(production, static_cast<FactionId>(faction)) == extractor.storage_id) status.owner = static_cast<int>(faction);
            }
        }
        for (const auto& capture : held.captures) {
            const auto* faction = components.get_component<Faction>(capture.unit);
            if (capture.node != id || !faction) continue;
            status.capturing = true;
            status.capturing_faction = static_cast<int>(faction->faction_id);
        }
        sites.push_back(status);
    }
    std::sort(sites.begin(), sites.end(), [](const auto& a, const auto& b) { return a.id < b.id; });   // total-order: one per node id
    return sites;
}

std::vector<FuelDepotStatus> fuel_depots(const ProductionState& production, const FuelState& fuel,
                                         const ComponentManager& components) {
    std::vector<FuelDepotStatus> depots;
    for (const auto& [id, node] : production.resource_nodes) {
        if (node.type != ResourceNode::Type::ENERGY) continue;
        FuelDepotStatus status{id, node.x, node.y, node.amount, node.max_amount};
        const EntityId holder = economy::fuel_depot_holder(production, id);
        for (size_t faction = 0; faction < kSideCount && holder != INVALID_ENTITY; ++faction) {
            if (construction::faction_storage(production, static_cast<FactionId>(faction)) == holder) {
                status.owner = static_cast<int>(faction);
            }
        }
        for (const auto& capture : fuel.captures) {
            const auto* faction = components.get_component<Faction>(capture.unit);
            if (capture.depot != id || !faction) continue;
            status.capturing = true;
            status.capturing_faction = static_cast<int>(faction->faction_id);
        }
        depots.push_back(status);
    }
    std::sort(depots.begin(), depots.end(),   // total-order: one per node id
        [](const FuelDepotStatus& a, const FuelDepotStatus& b) { return a.id < b.id; });
    return depots;
}

}  // namespace rts::economy
