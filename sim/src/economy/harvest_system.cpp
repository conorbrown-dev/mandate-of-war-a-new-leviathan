#include "production/production_system.hpp"
#include "economy/harvest_system.hpp"

#include "ecs/components/harvester.hpp"

namespace rts::economy {

void harvest_system(ProductionState& production, ComponentManager& components, const EntityManager& alive) {
    for (const auto entity_id : components.view<Harvester>(alive.get_entities())) {
        auto* harvester = components.get_component<Harvester>(entity_id);
        if (!harvester) continue;
        
        construction::extract_resource(production, harvester->node_id);
    }
}

}  // namespace rts::economy
