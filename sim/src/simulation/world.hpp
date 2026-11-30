#pragma once
// The world: everything a match is made of, and nothing else. Components, and the resources.
//
// MOW_WORLD_RESOURCES is the one list of them. The MatchWorld struct is made from it, so a resource
// cannot be added without being in the list, and each line says how it stands with saves and the
// full-state hash:
//   Saved         written by Simulation::write_full_state (simulation_state.cpp), read back by
//                 read_full_state, and part of full_state_hash.
//   Derived       rebuilt from saved state before it is used. Not state.
//   Presentation  written by the rules for the view; no rule reads it. Not saved.
//   Host          how orders are being supplied from outside, like the network port. Not saved.
//   Record        the output record of the match, not an input to it. Not saved.
// tests/test_world_resources.cpp walks this list and fails for a resource it has no way to
// change, a Saved one whose change the hash does not see or a load does not bring back, and one
// said not to be saved whose change the hash does see.
// Simulation::start() puts every resource back for the next match, apart from what a host sets up
// before it; tests/test_world_reuse.cpp walks the list for that.
//
// The systems and the managers hold none of a match's state: a manager is bound to its resource
// here (RequisitionManager to `requisitions`, and so on). A class that is itself the resource
// (Terrain, RoadNetwork, PowerGrid and the like) is plain state with its own operations.

#include <cstdint>
#include <vector>

#include "ai/ai_state.hpp"
#include "combat/combat_state.hpp"
#include "combat/projectile_state.hpp"
#include "ecs/component_manager.hpp"
#include "ecs/components/territorial_control.hpp"
#include "ecs/entity.hpp"
#include "logistics/logistics_state.hpp"
#include "network/types.hpp"
#include "production/production_state.hpp"
#include "production/requisition_state.hpp"
#include "simulation/command_manager.hpp"
#include "simulation/control_point_battle.hpp"
#include "simulation/layout_definition.hpp"
#include "simulation/match_record.hpp"
#include "simulation/ports.hpp"
#include "simulation/power_grid.hpp"
#include "simulation/reinforcement_delivery.hpp"
#include "simulation/road_network.hpp"
#include "simulation/terrain.hpp"
#include "simulation/world_state.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts {

enum class ResourceKind : std::uint8_t { Saved, Derived, Presentation, Host, Record };

// R(type, member, kind, initialiser)
#define MOW_WORLD_RESOURCES(R)                                          \
    R(RunState, run, Saved, {})                                         \
    R(TheaterState, theater, Saved, {})                                 \
    /* Match references never alias a later spawn. */                   \
    R(EntityManager, entities, Saved, {false})                          \
    R(ComponentManager, components, Saved, {})                          \
    R(UnitRoster, roster, Saved, {})                                    \
    R(CommandLog, command_log, Saved, {})                               \
    R(CommandManager, commands, Saved, {})                              \
    R(MatchState, match, Saved, {})                                     \
    R(SiteState, sites, Saved, {})                                      \
    R(FuelState, fuel, Saved, {})                                       \
    R(PowerWorkState, power_work, Saved, {})                            \
    R(TransportState, transport, Saved, {})                             \
    R(LayoutState, layout, Saved, {})                                   \
    R(WorldSummary, summary, Saved, {})                                 \
    R(DeliveryRule, delivery_rule, Saved, {})                           \
    R(ProductionState, production, Saved, {})                           \
    /* Units' shots and orders are components. */                       \
    R(std::vector<EntityId>, damaged_entities, Saved, {})               \
    R(ProjectileState, projectiles, Saved, {})                          \
    R(AiState, ai, Saved, {})                                           \
    R(BuildLog, build_log, Saved, {})                                   \
    R(Terrain, terrain, Saved, {})                                      \
    R(RoadNetwork, roads, Saved, {})                                    \
    R(PowerGrid, power_grid, Saved, {})                                 \
    R(PortNetwork, ports, Saved, {})                                    \
    R(TerritorialControlManager, territory, Saved, {})                  \
    R(ControlPointBattle, control_points, Saved, {})                    \
    R(ReinforcementDelivery, reinforcement_delivery, Saved, {})         \
    R(RequisitionState, requisitions, Saved, {})                        \
    R(LogisticsState, logistics, Saved, {})                             \
    R(NavigationGrids, grids, Saved, {})                                \
    R(SpatialGrid, spatial, Saved, {Fixed::from_int(100)})              \
    R(SightState, sight, Saved, {})                                     \
    R(ContactGrid, contacts, Saved, {})                                 \
    R(CombatObservers, observers, Derived, {})                          \
    R(PresentationEvents, events, Presentation, {})                     \
    R(PlaybackScript, playback, Host, {})                               \
    R(MatchRecord, match_record, Record, {})

struct MatchWorld {
#define MOW_DECLARE_RESOURCE(type, member, kind, init) type member init;
    MOW_WORLD_RESOURCES(MOW_DECLARE_RESOURCE)
#undef MOW_DECLARE_RESOURCE
};

struct WorldResourceInfo {
    const char* name;
    ResourceKind kind;
};

inline constexpr WorldResourceInfo kWorldResources[] = {
#define MOW_DESCRIBE_RESOURCE(type, member, kind, init) {#member, ResourceKind::kind},
    MOW_WORLD_RESOURCES(MOW_DESCRIBE_RESOURCE)
#undef MOW_DESCRIBE_RESOURCE
};

}  // namespace rts
