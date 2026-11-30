#include "test_framework.hpp"

#include "simulation/simulation.hpp"
#include "support/simulation_test_access.hpp"
TEST(economy_resource_node_count) {
    using namespace rts;

    Simulation sim;
    sim.start();

    ResourceNode node{};
    node.x = Fixed::from_int(100);
    node.y = Fixed::from_int(100);
    node.amount = Amount::from_int(1000);
    node.max_amount = Amount::from_int(1000);
    node.depleted = false;
    node.type = ResourceNode::Type::METAL;
    test_access(sim).production_manager().add_resource_node(1, node);

    if (test_access(sim).production_manager().resource_nodes().size() != 1) {
        throw std::runtime_error("Expected 1 resource node");
    }

    sim.stop();
}

namespace {
rts::Storage legacy_storage() {
    rts::Storage storage{};
    storage.x = rts::Fixed::from_int(100);
    storage.y = rts::Fixed::from_int(100);
    storage.metal_capacity = rts::Amount::from_int(5000);
    storage.energy_capacity = rts::Amount::from_int(5000);
    return storage;
}
}  // namespace

TEST(economy_storage_info) {
    using namespace rts;

    Simulation sim;
    sim.start();

    test_access(sim).production_manager().add_storage(1, legacy_storage());

    const auto found = test_access(sim).production_manager().storages().find(1);

    if (found == test_access(sim).production_manager().storages().end()) {
        throw std::runtime_error("the storage should be there");
    }

    if (found->second.metal_capacity != Amount::from_int(5000)) {
        throw std::runtime_error("Metal capacity should be 5000");
    }
    if (found->second.energy_capacity != Amount::from_int(5000)) {
        throw std::runtime_error("Energy capacity should be 5000");
    }

    sim.stop();
}

TEST(economy_tactical_storage_info) {
    using namespace rts;
    Simulation sim;
    sim.start();
    Storage storage{};
    storage.x = Fixed::from_int(10);
    storage.y = Fixed::from_int(20);
    storage.tactical.materials = {Amount::zero(), Amount::from_int(500), Amount::zero()};
    storage.tactical.fuel = {Amount::zero(), Amount::from_int(300)};
    storage.tactical.power = {Amount::from_int(100), Amount::from_int(70)};
    if (!test_access(sim).production_manager().add_tactical_storage(9, storage)) throw std::runtime_error("Expected tactical storage");
    const auto* resources = test_access(sim).production_manager().tactical_resources(9);
    if (!resources) throw std::runtime_error("Expected tactical storage info");
    if (resources->materials.current != Amount::zero() || resources->materials.max != Amount::from_int(500) ||
        resources->fuel.current != Amount::zero() || resources->fuel.capacity != Amount::from_int(300))
        throw std::runtime_error("Tactical storage capacity state mismatch");
    if (resources->power.generation_mw != Amount::from_int(100) || resources->power.demand_mw != Amount::from_int(70) ||
        resources->power.reserve_mw() != Amount::from_int(30))
        throw std::runtime_error("Tactical power snapshot mismatch");
    storage.tactical.materials.max = -Amount::one();
    if (test_access(sim).production_manager().add_tactical_storage(10, storage) || test_access(sim).production_manager().tactical_resources(10))
        throw std::runtime_error("A negative Material capacity is refused");
    storage.tactical.materials.max = Amount::from_int(500);
    storage.tactical.fuel.capacity = -Amount::one();
    if (test_access(sim).production_manager().add_tactical_storage(10, storage) || test_access(sim).production_manager().tactical_resources(10))
        throw std::runtime_error("A negative Fuel capacity is refused");
    sim.stop();
}

TEST(economy_queue_size) {
    using namespace rts;

    Simulation sim;
    sim.start();

    test_access(sim).production_manager().add_storage(1, legacy_storage());
    ProductionLine line{};
    line.storage_id = 1;
    line.build_speed_metal = Amount::from_int(10);
    line.build_speed_energy = Amount::from_int(10);
    line.active_jobs = 0;
    line.max_jobs = 2;
    test_access(sim).production_manager().add_production_line(1, line);

    const auto found = test_access(sim).production_manager().production_lines().find(1);
    if (found == test_access(sim).production_manager().production_lines().end() || !found->second.queue.empty()) {
        throw std::runtime_error("Queue should be empty initially");
    }

    sim.stop();
}

TEST(economy_get_completed_build_count) {
    using namespace rts;

    Simulation sim;
    sim.start();

    const int completed = test_access(sim).production_manager().get_construction_count();
    if (completed < 0) {
        throw std::runtime_error("Completed build count should be non-negative");
    }

    sim.stop();
}
