#pragma once
// What a unit can do about territory, and the operations on it. A unit's list lasts the match.

#include <algorithm>
#include <map>
#include <vector>

#include "ecs/component_manager.hpp"
#include "ecs/components/factions.hpp"

namespace rts {

// In the order they were given.
struct UnitCapabilities {
    std::vector<SeizureCapability> list;
};

// The capability table of a save, in ascending unit id.
using CapabilityTable = std::map<EntityId, std::vector<SeizureCapability>>;

inline bool has_capability(const ComponentManager& components, EntityId unit, SeizureCapability capability) {
    const auto* held = components.get_component<UnitCapabilities>(unit);
    return held && std::find(held->list.begin(), held->list.end(), capability) != held->list.end();
}

inline void assign_capability(ComponentManager& components, EntityId unit, SeizureCapability capability) {
    if (auto* held = components.get_component<UnitCapabilities>(unit)) held->list.push_back(capability);
    else components.add_component(unit, UnitCapabilities{{capability}});
}

inline CapabilityTable collect_capabilities(const ComponentManager& components) {
    CapabilityTable table;
    for (const EntityId unit : components.view<UnitCapabilities>())
        table.emplace_hint(table.end(), unit, components.get_component<UnitCapabilities>(unit)->list);
    return table;
}

inline void place_capabilities(CapabilityTable&& table, ComponentManager& components) {
    for (auto& [unit, list] : table) components.add_component(unit, UnitCapabilities{std::move(list)});
}

}  // namespace rts
