#include "logistics/intelligence_records.hpp"

#include <algorithm>

namespace rts::air {

void update_intelligence(const LogisticsWorld& w, EntityId entity_id, Fixed x, Fixed y, uint32_t tick, FactionId observer) {

    Intelligence intel;
    intel.entity_id = entity_id;
    intel.last_x = x;
    intel.last_y = y;
    intel.last_seen_tick = tick;
    intel.fresh_ticks_left = Intelligence::kFreshTicks;
    intel.currently_observed = true;
    intel.observer = observer;
    w.state.intelligence_memory.erase(entity_id);
    w.components.add_component<Intelligence>(entity_id, intel);
}

Intelligence* find_intelligence(const LogisticsWorld& w, EntityId entity_id) {
    
    if (auto* live = w.components.get_component<Intelligence>(entity_id)) {
        return live;
    }
    auto remembered = w.state.intelligence_memory.find(entity_id);
    return remembered == w.state.intelligence_memory.end() ? nullptr : &remembered->second;
}

const Intelligence* find_intelligence(const ComponentManager& components, const LogisticsState& state, EntityId entity_id) {
    if (const auto* live = components.get_component<Intelligence>(entity_id)) return live;
    auto remembered = state.intelligence_memory.find(entity_id);
    return remembered == state.intelligence_memory.end() ? nullptr : &remembered->second;
}

void archive_intelligence(const LogisticsWorld& w, EntityId entity_id) {
    if (const auto* intel = w.components.get_component<Intelligence>(entity_id)) {
        Intelligence remembered = *intel;
        remembered.currently_observed = false;
        w.state.intelligence_memory[entity_id] = remembered;
        w.components.remove_component<Intelligence>(entity_id);
    }
}

std::vector<Intelligence> intelligence_snapshot(const ComponentManager& components, const LogisticsState& state) {
    std::vector<Intelligence> snapshot;
    snapshot.reserve(state.intelligence_memory.size());
    for (const auto& [entity_id, intel] : state.intelligence_memory) snapshot.push_back(intel);
    for (auto entity_id : components.entities_with<Intelligence>()) {
        if (const auto* intel = components.get_component<Intelligence>(entity_id)) snapshot.push_back(*intel);
    }
    // An entity's record is either live or remembered, never both.
    std::sort(snapshot.begin(), snapshot.end(), [](const Intelligence& a, const Intelligence& b) {   // total-order: one record per id
        return a.entity_id < b.entity_id;
    });
    return snapshot;
}

void clear_intelligence_memory(LogisticsState& state, EntityId entity_id) {
    state.intelligence_memory.erase(entity_id);
}

}  // namespace rts::air
