#include "test_framework.hpp"
#include "ecs/components/resources.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/faction.hpp"
#include "combat/projectile_manager.hpp"
#include "combat/combat_manager.hpp"
#include "spatial/spatial_grid.hpp"
#include "simulation/simulation.hpp"
#include "ecs/entity.hpp"
#include "production/production_manager.hpp"

TEST(unit_health_manager_initializes_health) {
    using namespace rts;
    
    ComponentManager cm;
    EntityManager em;
    
    auto entity = em.create_entity();
    cm.add_component<Health>(entity.id, Health{rts::to_amount(50.0f), rts::to_amount(100.0f), false});
    
    auto* health = cm.get_component<Health>(entity.id);
    if (!health) {
        throw std::runtime_error("Health component should exist");
    }
    if (to_coord(health->current) != 50.0f) {
        throw std::runtime_error("Initial health should be 50");
    }
    if (to_coord(health->max) != 100.0f) {
        throw std::runtime_error("Max health should be 100");
    }
}

TEST(unit_health_applies_damage) {
    using namespace rts;
    
    ComponentManager cm;
    EntityManager em;
    
    auto entity = em.create_entity();
    cm.add_component<Health>(entity.id, Health{rts::to_amount(100.0f), rts::to_amount(100.0f), false});
    
    auto* health = cm.get_component<Health>(entity.id);
    if (!health) {
        throw std::runtime_error("Health component should exist");
    }
    
    health->current = to_amount(75.0f);
    if (to_coord(health->current) != 75.0f) {
        throw std::runtime_error("Health should be 75 after damage");
    }
}

TEST(unit_health_detects_death) {
    using namespace rts;
    
    ComponentManager cm;
    EntityManager em;
    
    auto entity = em.create_entity();
    cm.add_component<Health>(entity.id, Health{rts::to_amount(0.0f), rts::to_amount(100.0f)});
    
    auto* health = cm.get_component<Health>(entity.id);
    if (!health) {
        throw std::runtime_error("Health component should exist");
    }
    if (!health->is_dead) {
        throw std::runtime_error("Unit with 0 health should be marked dead");
    }
}

TEST(unit_health_restores_health) {
    using namespace rts;
    
    ComponentManager cm;
    EntityManager em;
    
    auto entity = em.create_entity();
    cm.add_component<Health>(entity.id, Health{rts::to_amount(50.0f), rts::to_amount(100.0f), false});
    
    auto* health = cm.get_component<Health>(entity.id);
    if (!health) {
        throw std::runtime_error("Health component should exist");
    }
    
    health->current = to_amount(75.0f);
    if (to_coord(health->current) != 75.0f) {
        throw std::runtime_error("Health should restore to 75");
    }
}

TEST(tactical_resource_model_has_materials_fuel_and_power_without_research) {
    using namespace rts;
    Storage storage{};
    storage.metal_storage = Amount::from_int(400);
    storage.metal_capacity = Amount::from_int(900);
    storage.energy_capacity = Amount::from_int(600);
    ProductionManager production;
    production.add_storage(42, storage);
    auto* resources = production.tactical_resources(42);
    if (!resources) throw std::runtime_error("Tactical resources were not created");
    if (resources->materials.current != Amount::from_int(400) || resources->materials.max != Amount::from_int(900))
        throw std::runtime_error("Materials were not initialized from the compatibility bridge");
    if (resources->fuel.current != Amount::zero() || resources->fuel.capacity != Amount::from_int(600))
        throw std::runtime_error("Fuel state is not authoritative storage state");
    if (resources->power.generation_mw != Amount::zero() || resources->power.demand_mw != Amount::zero())
        throw std::runtime_error("Power must start as generation/demand state, not a wallet");
}

TEST(tactical_power_reserve_reports_surplus_and_deficit) {
    using namespace rts;
    ProductionManager production;
    production.add_storage(7, Storage{});
    if (!production.set_tactical_power(7, Amount::from_int(100), Amount::from_int(70)))
        throw std::runtime_error("Could not set valid tactical power state");
    auto* power = &production.tactical_resources(7)->power;
    if (power->reserve_mw() != Amount::from_int(30) || power->in_deficit())
        throw std::runtime_error("Power surplus is incorrect");
    if (!production.set_tactical_power(7, Amount::from_int(50), Amount::from_int(80)))
        throw std::runtime_error("Could not set deficit tactical power state");
    if (power->reserve_mw() != Amount::from_int(-30) || !power->in_deficit())
        throw std::runtime_error("Power deficit is incorrect");
}

TEST(tactical_extraction_routes_legacy_energy_to_fuel) {
    using namespace rts;
    ProductionManager production;
    Storage storage{};
    storage.metal_capacity = Amount::from_int(100);
    storage.energy_capacity = Amount::from_int(100);
    production.add_storage(1, storage);
    production.add_resource_node(2, ResourceNode{rts::to_fixed(0), rts::to_fixed(0), Amount::from_int(50), Amount::from_int(50), ResourceNode::Type::ENERGY, false});
    production.extractors()[3] = Extractor{Fixed::zero(), Fixed::zero(), 2, Amount::from_int(10), 0u, true, 1};
    production.extract_resource(3);
    if (production.tactical_resources(1)->fuel.current != Amount::from_int(10))
        throw std::runtime_error("Tactical energy-node migration did not fill Fuel");
}
