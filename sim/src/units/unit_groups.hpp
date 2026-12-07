#pragma once
// Units: groups. A fighting ground vehicle is never ordered alone: one order brings a group of them
// (group_size), and every order to one member goes to all of the group's living members
// (simulation/command_application.cpp). Every member, and every soldier figure of an infantry
// formation, counts toward the unit cap.

#include <vector>

#include "ecs/components/factions.hpp"
#include "units/unit_roster.hpp"

namespace rts::units {

// How many units one order of this kind brings: one, unless it is a fighting ground vehicle.
int group_size(const UnitPrototype& prototype);
int group_size(UnitType type);
// What one unit of this kind counts toward the unit cap: its figures for an infantry formation,
// otherwise one.
int cap_weight(const UnitPrototype& prototype);
int cap_weight(UnitType type);
// What one order of this kind counts toward the cap: its group, each member by its weight.
int order_weight(UnitType type);
// Whether one more order of this kind fits under the faction's cap, besides `reserved`.
bool room_for_order(const UnitRoster& roster, FactionId faction, UnitType type, int reserved = 0);

// One order's units, standing in a block around a point: the first at the point, the rest beside
// it. All or nothing on the cap. Returns the first member's id, or -1 if none could stand there.
int spawn_group(const SpawnWorld& w, Fixed x, Fixed y, UnitType type, FactionId faction);

// Puts units already standing into one group, named by the lowest id among them. A single unit
// is left as it is.
void form_group(ComponentManager& components, std::vector<EntityId> members);

// The group a unit belongs to, or INVALID_ENTITY for a unit on its own.
EntityId group_of(const ComponentManager& components, EntityId unit);

}  // namespace rts::units
