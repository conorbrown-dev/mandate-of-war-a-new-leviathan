#pragma once
// Logistics: a VTOL's way home. It flies to the nearest friendly airfield or recovery facility,
// or beside its command post when its side has neither, and sets down vertically, with no runway
// or queue. An airbase or carrier then services it from its stores over time; a map airfield or
// the command post does it at once, free.

#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"
#include "logistics/logistics_world.hpp"
#include "production/production.hpp"
#include "simulation/number_types.hpp"
#include "simulation/terrain.hpp"
#include "territory/installations.hpp"

namespace rts::air {

struct VtolReturnWorld {
    LogisticsWorld logistics;
    const TerritoryState& territory;
    ProductionState& production;
};

// Where a returning VTOL sets down. `facility` is set only for an airbase or carrier.
struct VtolRecoveryPoint {
    Fixed x{};
    Fixed y{};
    EntityId facility = INVALID_ENTITY;
};

// False when its side has nowhere to take it.
bool vtol_recovery_point(const VtolReturnWorld& w, EntityId vtol, VtolRecoveryPoint& point);
// One tick of the flight home, chosen again each tick, so a lost airfield or a full carrier deck
// sends it on. With nowhere left to go it holds where it is.
void fly_vtol_home(const VtolReturnWorld& w, const Terrain& terrain, EntityId vtol);

}  // namespace rts::air
