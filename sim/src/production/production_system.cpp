#include "production/production_system.hpp"

#include <algorithm>
#include <vector>

namespace rts::construction {

void extract_resource(ProductionState& state, EntityId extractor_id) {
    auto found = state.extractors.find(extractor_id);
    if (found == state.extractors.end()) return;
    auto& extractor = found->second;
    auto node_it = state.resource_nodes.find(extractor.resource_node_id);
    if (!extractor.active || node_it == state.resource_nodes.end() ||
        extractor.extraction_rate <= Amount::zero()) return;
    auto& node = node_it->second;
    if (node.depleted) return;
    Amount amount = mow::sim::min(node.amount, extractor.extraction_rate);
    auto storage = state.storages.find(extractor.storage_id);
    Amount* balance = nullptr;
    if (storage != state.storages.end()) {
        Amount capacity;
        switch (node.type) {
            case ResourceNode::Type::METAL:
                balance = &storage->second.tactical.materials.current;
                capacity = storage->second.tactical.materials.max;
                break;
            case ResourceNode::Type::ENERGY:
                balance = &storage->second.tactical.fuel.current;
                capacity = storage->second.tactical.fuel.capacity;
                break;
        }
        amount = mow::sim::min(amount, mow::sim::max(Amount::zero(), capacity - *balance));
    }
    if (amount <= Amount::zero()) return;
    if (balance) *balance += amount;
    if (storage != state.storages.end() && node.type == ResourceNode::Type::METAL)
        storage->second.metal_storage = storage->second.tactical.materials.current;
    if (storage != state.storages.end() && node.type == ResourceNode::Type::ENERGY)
        storage->second.energy_storage = storage->second.tactical.fuel.current;
    node.amount -= amount;
    node.depleted = node.amount <= Amount::zero();
    ++state.extraction_count;
}

void run_extractors(ProductionState& state) {
    std::vector<EntityId> ids;
    for (const auto& [id, extractor] : state.extractors) ids.push_back(id);
    std::sort(ids.begin(), ids.end());   // total-order: ids are unique
    for (auto id : ids) extract_resource(state, id);
}

void run_production_lines(ProductionState& state) {
    std::vector<EntityId> ids;
    for (const auto& [id, line] : state.production_lines) ids.push_back(id);
    std::sort(ids.begin(), ids.end());   // total-order: ids are unique
    for (auto id : ids) {
        auto& line = state.production_lines.at(id);
        line.active_jobs = 0;
        if (line.queue.empty()) continue;
        auto& entry = line.queue.front();
        auto storage = state.storages.find(line.storage_id);
        if (storage == state.storages.end() || entry.total_ticks == 0) continue;
        const bool is_unit = entry.type == ConstructionQueueEntry::Type::UNIT;
        const auto slots = state.unit_slots.find(entry.faction_id);
        if (is_unit && slots != state.unit_slots.end() && slots->second <= 0) continue;
        const std::uint32_t after = entry.done_ticks + 1;
        const bool finishes = after >= entry.total_ticks;
        Amount metal, fuel;
        if (entry.pays_as_built) {
            // By now the job has cost this share of its price, rounded down to a millionth, and all
            // of it when it finishes, so the charges add up to exactly the price.
            const auto owed = [&](Amount price) { return mow::sim::share(price, after, entry.total_ticks); };
            metal = owed(entry.total_cost_metal) - entry.paid_metal;
            fuel = owed(entry.total_cost_fuel) - entry.paid_fuel;
        }
        auto& funds = storage->second;
        if (funds.tactical.materials.current < metal || funds.tactical.fuel.current < fuel) continue;
        funds.tactical.materials.current -= metal;
        funds.metal_storage = funds.tactical.materials.current;
        if (fuel > Amount::zero()) {
            funds.tactical.fuel.current -= fuel;
            funds.energy_storage = funds.tactical.fuel.current;
        }
        entry.paid_metal += metal;
        entry.paid_fuel += fuel;
        entry.done_ticks = after;
        line.active_jobs = 1;
        if (finishes) {
            state.completed_constructions.push_back({entry.entity_id, entry.unit_type, entry.faction_id, entry.target_x, entry.target_y,
                entry.type == ConstructionQueueEntry::Type::BUILDING, entry.structure_type, entry.graded_structure});
            if (is_unit && slots != state.unit_slots.end()) --slots->second;
            line.queue.pop(); // no reference to the popped entry may survive
            ++state.construction_count;
        }
    }
}

void count_transports(ProductionState& state) {
    
    for (auto& [id, transport] : state.transports) {
        (void)id;
        state.transport_count++;
    }
}

void production_system(ProductionState& state) {
    run_extractors(state);
    run_production_lines(state);
    count_transports(state);
}

}  // namespace rts::construction
