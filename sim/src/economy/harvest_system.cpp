#include "economy/harvest_system.hpp"

#include "ecs/components/harvester.hpp"

namespace rts::economy {

void harvest_system(ProductionManager& production, ComponentManager& components, const EntityManager& alive) {
    auto harvesters = components.entities_with<Harvester>(alive.get_entities());
    
    for (auto entity_id : harvesters) {
        auto* harvester = components.get_component<Harvester>(entity_id);
        if (!harvester) continue;
        
        production.extract_resource(harvester->node_id);
    }
}

}  // namespace rts::economy
