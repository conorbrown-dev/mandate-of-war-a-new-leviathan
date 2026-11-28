#include "economy/harvest_system.hpp"

#include "ecs/components/harvester.hpp"

namespace rts::economy {

void harvest_system(ProductionManager& production, ComponentManager& components, const EntityManager& alive) {
    for (const auto entity_id : components.view<Harvester>(alive.get_entities())) {
        auto* harvester = components.get_component<Harvester>(entity_id);
        if (!harvester) continue;
        
        production.extract_resource(harvester->node_id);
    }
}

}  // namespace rts::economy
