#include "economy/site_capture_system.hpp"

#include "data/balance_rules.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/harvester.hpp"
#include "simulation/motion_math.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::economy {

void site_capture_system(const SiteCaptureWorld& w) {
    std::erase_if(w.sites.captures, [&w](const SiteCapture& capture) {
        const auto node = w.production.resource_nodes().find(capture.node);
        const auto extractor = w.production.extractors().find(capture.extractor);
        const auto* position = w.components.get_component<Position>(capture.unit);
        const auto* faction = w.components.get_component<Faction>(capture.unit);
        const auto* health = w.components.get_component<Health>(capture.unit);
        if (node == w.production.resource_nodes().end() || extractor == w.production.extractors().end() ||
            !position || !faction || (health && health->is_dead)) return true;
        if (motion::within(node->second.x - position->x, node->second.y - position->y, balance_rules().economy.site_capture_radius)) {
            extractor->second.storage_id = w.production.faction_line(faction->faction_id);
            w.components.add_component(capture.unit, Harvester{capture.node, 0u, Amount::zero()});
            return true;
        }
        const auto target = w.orders.move_targets.find(capture.unit);
        return target == w.orders.move_targets.end() ||
            !motion::within(node->second.x - target->second.arrival.x,
                            node->second.y - target->second.arrival.y, balance_rules().economy.site_capture_radius);
    });
}

}  // namespace rts::economy
