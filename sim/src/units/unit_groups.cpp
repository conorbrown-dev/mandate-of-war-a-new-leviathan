#include "units/unit_groups.hpp"

#include <algorithm>

#include "data/balance_rules.hpp"
#include "ecs/components/unit_group.hpp"

namespace rts::units {

namespace {
const UnitPrototype* prototype_of(UnitType type) {
    const auto found = get_unit_prototypes().find(type);
    return found == get_unit_prototypes().end() ? nullptr : &found->second;
}
}  // namespace

int group_size(const UnitPrototype& p) {
    const bool fighting_vehicle = !p.is_aircraft && !p.is_naval && !p.construction_unit && !p.cargo_transport &&
        p.soldiers == 0;
    if (!fighting_vehicle) return 1;
    return p.group_size > 0 ? p.group_size : balance_rules().economy.ground_group_size;
}

int group_size(UnitType type) {
    const auto* p = prototype_of(type);
    return p ? group_size(*p) : 1;
}

int cap_weight(const UnitPrototype& p) { return p.soldiers > 0 ? std::max(1, p.figures) : 1; }

int cap_weight(UnitType type) {
    const auto* p = prototype_of(type);
    return p ? cap_weight(*p) : 1;
}

int order_weight(UnitType type) {
    const auto* p = prototype_of(type);
    return p ? group_size(*p) * cap_weight(*p) : 1;
}

bool room_for_order(const UnitRoster& roster, FactionId faction, UnitType type, int reserved) {
    return unit_count(roster, faction) + reserved + order_weight(type) <= unit_cap(roster);
}

int spawn_group(const SpawnWorld& w, Fixed x, Fixed y, UnitType type, FactionId faction) {
    const auto* p = prototype_of(type);
    if (!p || !room_for_order(w.roster, faction, type)) return -1;
    const int first = create_unit_with_type(w, x, y, type, faction);
    const int size = group_size(*p);
    if (first < 0 || size <= 1) return first;
    // A square block spaced as a formation move spaces hulls, the first member at a corner.
    int columns = 1;
    while (columns * columns < size) ++columns;
    const Fixed step = Fixed::from_int(2) * p->footprint_radius * balance_rules().movement.formation_hull_spacing;
    std::vector<EntityId> members{static_cast<EntityId>(first)};
    for (int k = 1; k < size; ++k) {
        const Fixed member_x = x + step * Fixed::from_int(k % columns);
        const Fixed member_y = y + step * Fixed::from_int(k / columns);
        // Where the block's spot is refused, the member stands at the first's point; separation
        // moves it out.
        int member = create_unit_with_type(w, member_x, member_y, type, faction);
        if (member < 0) member = create_unit_with_type(w, x, y, type, faction);
        if (member >= 0) members.push_back(static_cast<EntityId>(member));
    }
    form_group(w.components, std::move(members));
    return first;
}

void form_group(ComponentManager& components, std::vector<EntityId> members) {
    if (members.size() < 2) return;
    const EntityId name = *std::min_element(members.begin(), members.end());
    for (const EntityId member : members) components.add_component(member, UnitGroup{name});
}

EntityId group_of(const ComponentManager& components, EntityId unit) {
    const auto* group = components.get_component<UnitGroup>(unit);
    return group ? group->id : INVALID_ENTITY;
}

}  // namespace rts::units
