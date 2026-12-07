#pragma once
// The group a unit was ordered in. Fighting ground vehicles come from one order as a group (units/
// unit_groups.hpp), and every order to one of them goes to all of its living members.

#include <map>

#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"

namespace rts {

struct UnitGroup {
    // The group's first member: the lowest id in it, kept as the group's name after that member is
    // gone.
    EntityId id = INVALID_ENTITY;
};

// The group table of a save: each grouped unit and its group, in ascending unit id.
using GroupTable = std::map<EntityId, EntityId>;

inline GroupTable collect_groups(const ComponentManager& components) {
    GroupTable table;
    for (const EntityId unit : components.view<UnitGroup>())
        table.emplace_hint(table.end(), unit, components.get_component<UnitGroup>(unit)->id);
    return table;
}

inline void place_groups(const GroupTable& table, ComponentManager& components) {
    for (const auto& [unit, group] : table) components.add_component(unit, UnitGroup{group});
}

}  // namespace rts
