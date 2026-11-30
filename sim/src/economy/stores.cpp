#include "economy/stores.hpp"

namespace rts::economy {

void add_storage(ProductionState& state, EntityId storage_id, const Storage& storage) {
    Storage migrated = storage;
    // TEMPORARY Phase-1 bridge: legacy content creates Energy wallets.  They
    // are not Power; preserve them solely for old queues while exposing a
    // capacity-based Power state to new code. Remove in Phase 2.
    migrated.tactical.materials = {storage.metal_storage, storage.metal_capacity, Amount::zero()};
    migrated.tactical.fuel = {Amount::zero(), storage.energy_capacity};
    migrated.tactical.power = {};
    state.storages[storage_id] = migrated;
}

bool add_tactical_storage(ProductionState& state, EntityId storage_id, const Storage& storage) {
    if (storage.tactical.materials.max < Amount::zero() || storage.tactical.fuel.capacity < Amount::zero()) return false;
    state.storages[storage_id] = storage;
    return true;
}

const TacticalResources* tactical_resources(const ProductionState& state, EntityId storage_id) {
    const auto it = state.storages.find(storage_id);
    return it == state.storages.end() ? nullptr : &it->second.tactical;
}

TacticalResources* tactical_resources(ProductionState& state, EntityId storage_id) {
    const auto it = state.storages.find(storage_id);
    return it == state.storages.end() ? nullptr : &it->second.tactical;
}

bool set_tactical_power(ProductionState& state, EntityId storage_id, Amount generation_mw, Amount demand_mw) {
    if (generation_mw < Amount::zero() || demand_mw < Amount::zero()) return false;
    auto* resources = tactical_resources(state, storage_id);
    if (!resources) return false;
    resources->power = {generation_mw, demand_mw};
    return true;
}

void update_storage(ProductionState& state, EntityId storage_id, Amount metal, Amount energy) {
    auto it = state.storages.find(storage_id);
    if (it != state.storages.end()) {
        it->second.tactical.materials.current = mow::sim::clamp(it->second.tactical.materials.current + metal, Amount::zero(), it->second.tactical.materials.max);
        it->second.tactical.fuel.current = mow::sim::clamp(it->second.tactical.fuel.current + energy, Amount::zero(), it->second.tactical.fuel.capacity);
        it->second.metal_storage = it->second.tactical.materials.current;
        it->second.energy_storage = it->second.tactical.fuel.current;
    }
}

void add_production_line(ProductionState& state, EntityId line_id, const ProductionLine& line) {
    state.production_lines[line_id] = line;
}

void add_faction_production_line(ProductionState& state, FactionId faction_id, EntityId line_id) {
    state.faction_production_lines[faction_id] = line_id;
}

}  // namespace rts::economy
