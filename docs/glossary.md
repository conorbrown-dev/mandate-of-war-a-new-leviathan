# Glossary

The words used for the game's rules and the code names that go with them.
Paths are under `sim/src/` unless they start with another top-level folder. All
simulation types are in namespace `rts`, except the number types in `mow::sim`.

The modules named here are vocabulary. Their folders have not all been renamed or
separated: see `architecture/README.md`. Add a term here when you add one to the
code.

## Modules

| Term | Meaning | Code |
|---|---|---|
| Economy | A side's Materials, fuel and Power: where they are stored, how they arrive and what spends them | `economy/` (the `site_captures`, `fuel_depot_captures`, `fuel_shipments`, `unit_slots` and `harvest` systems, fuel and site orders), `production/` (`ProductionState`), `economy/resource_sites`, `economy/stores`, `ecs/components/resources.hpp`, `FuelState` and `SiteState` (`simulation/world_state.hpp`) |
| Production | Orders that are paid for, take time and produce something: units, structures, earthworks, roads | `production/` (`ProductionLine`, `ConstructionQueueEntry`, `CompletedConstruction`, `queue_orders`, `requisition_system`, the `engineer_builds` and `construction` systems, `construction_sites`) |
| Combat | Target choice, firing, shells, damage and destruction | `combat/` (the `combat` and `casualties` systems, `fire_pass`, `shell_system`, `ProjectileState`; a unit's `PendingFire` and `AttackOrder`, `CombatState` being their shape in a save) |
| Pathfinding | Where a unit can go and which way | `pathfinding/` (`Pathfinding`: A*, flow fields, line of sight; one grid each for ground, sea and air) |
| FogOfWar | What each side can see now, and what it remembers | `fog_of_war/` (`sight`, the `vision_refresh` and `player_intelligence` systems), `simulation/vision_map.hpp` (`VisionMap`), `simulation/sighting_log.hpp` (`Sighting`, `FactionSightings`), `SightState`; `Simulation::can_see`, `seen_enemies`, `last_known` |
| AI | The computer player. It orders units through the same command issuers as a player | `ai/` (`AIManager`, `AiPlayer`, `AiState`, `AIDoctrine`, `AIDifficulty`) |
| Logistics | Aircraft and ship supplies, airfields and carriers, runways, safe return and recovery | `logistics/` (`facility_lookup`, `safe_return`, `flight_deck_orders`, `intelligence_records`, `LogisticsState`, `SafeReturnEstimate`, `flight_orders`, the flight and aircraft-recovery systems); `ecs/components/{airbase,aircraft,carrier,naval_vessel,recovery_facility,recovery}.hpp` |
| Territory | The installations built to hold ground. Zones remain as saved state that only tests add to | `ecs/components/territorial_control.hpp` (`TerritoryState`, `ZoneData`, `InstallationData`, `InstallationState`), `territory/` (`installations`, `zones`, the `control_points` and `territory` systems) |
| Orders and movement | Giving, queueing and ending moves, and moving units | `movement/` (`movement_orders`, the `contact_grid`, `movement` and `separation` systems), the order components (`ecs/components/orders.hpp`) |
| Transport | Ordering forces to arrive and bringing them in | `transport/` (`transport_rules`, `delivery_orders`, `carrier_launch`, the `deliveries` and `reinforcements` systems), `TransportState` |
| Environment | Roads, the power grid and ports | `environment/` (their systems and the road and power orders) |
| Units | Spawning and removing a unit, and each side's count | `units/` (`unit_roster`, `unit_removal`), `UnitRoster` |
| The match | How it ends and what is recorded of it | `match/` (`match_result` and `match_record` systems, `match_digest`), `MatchState` |

## The machinery

| Term | Meaning | Code |
|---|---|---|
| Tick | One fixed step of the match, 1/20 second. The only unit of time in the rules | `Simulation::step`, `mow::sim::kTicksPerSecond` |
| System | One named stage of a tick | `SystemId`, `tick_schedule()` in `simulation/schedule.{hpp,cpp}`; the code is mostly in `<module>/<name>_system.{hpp,cpp}` |
| World | Everything a match is made of: the components and the resources, and nothing else | `MatchWorld` (`simulation/world.hpp`) |
| Resource | A piece of match state that is not a component. All are in one list, which says whether each is saved | `MOW_WORLD_RESOURCES`, `ResourceKind` (`simulation/world.hpp`); plain structs by subject in `simulation/world_state.hpp` and the `*_state.hpp` files |
| View | A walk over the entities that have some components, in ascending id order or in a given order, without a list being made | `ComponentManager::view` |
| Command buffer | Structural changes (make, end, add, remove) queued during a walk and applied in queue order | `CommandBuffer` (`ecs/command_buffer.hpp`) |
| Outliving component | One that ending its entity leaves in place until its own system or module takes it off | `outlives_entity` (`ecs/component_types.hpp`) |
| Table component | What a module keeps for a unit or facility, which a save writes as a table in the module's own section | `TableComponents` (`ecs/component_types.hpp`): `PendingFire`, `AttackOrder`, `FlightDeckOperations`, `SafeReturnCacheEntry`, `UnitCapabilities` |
| Clean start | What `Simulation::start()` does: every resource as in a new world, keeping only what a host set up before it | `simulation/simulation.cpp`, `tests/test_world_reuse.cpp` |
| AI player | What an AI may ask about a match and the orders it may give | `AiPlayer` (`ai/ai_player.hpp`) |
| Test seam | The one way a test writes to a match directly: `test_access(sim)`. No host may use it | `SimulationTestAccess` (`tests/support/simulation_test_access.hpp`) |
| Debug seam | The bridge's direct writes, for DEBUG methods only: `debug_world(sim)` | `SimulationDebugAccess` (`src/bridge/debug_access.hpp`) |
| Target index | The fire pass's scratch list of living units by cell, rebuilt by each pass; not state | `combat::TargetIndex` |
| Logistics world | What logistics' rules read and write: the components and `LogisticsState` | `air::LogisticsWorld` |
| Build identity | The number two builds must share to play over a network, made from the rule sources | `kNetworkBuildVersion` (generated `bridge/build_identity.hpp`) |
| Combat pass | What one combat pass is given besides the units: the sight rule and where to report | `CombatPass` (`combat/fire_pass.hpp`) |
| Errand order | The order errands were given in, which is the order they are acted on | `FuelCapture`, `SiteCapture`, `PowerTask` lists |
| Module context | A struct naming the state a system or a module's order reads and writes, such as `MovementWorld` or `SightView` | filled in by `simulation/world_access.cpp` and `Simulation::run_system` |
| Entity | An id. A match does not reuse ids | `EntityId`, `EntityManager` (`ecs/entity.hpp`) |
| Component | Plain data attached to an entity. Every type is in one list, and its place there is its number | `ComponentManager` (`ecs/component_manager.hpp`), `ecs/component_types.hpp`, `ecs/components/`, `spatial/spatial_grid.hpp` (`Position`, `Velocity`, `Health`, `UnitData`, `GroundSteering`) |
| Command | An order from a player: tick, player, entity, type, position, extra. It runs on its tick | `InputCommand`, `CommandType` (`network/types.hpp`), `CommandManager` |
| Order sink | Where a host's orders go instead of the queue while one is set; every issuer passes it. The tick's own orders do not | `Simulation::set_order_sink`, `encode_orders` |
| Issuer, refusal | An issuer queues a command; its refusal says, without changing anything, why an order would not be accepted now (empty text means it would) | `Simulation::issue_*`, `*_refusal` |
| Full state, state hash | Everything that decides what happens next, as bytes, and the hash of those bytes | `Simulation::write_full_state`, `full_state_hash` |
| Save | A versioned file of the full state (`MOWS`) | `simulation/save_game.hpp`, `src/content/save_file.hpp` |
| Replay | A match's setup, its orders other than the AI's, and checkpoint hashes (`MOWR`) | `simulation/replay_file.hpp`, `src/content/match_replay.hpp` |
| Match record | A JSON log of a match, for people and later analysis. Not state | `MatchRecord` |
| Golden | A checked-in list of hashes a build must reproduce | `tests/golden/scripted_match.hashes` and `skirmish_match.hashes`, one for every compiler; the older `legacy-msvc-windows.txt` is MSVC only |
| Desync | Two machines, or a replay and its match, whose state hashes differ at a tick | `net/` `DesyncReport`, `ReplayVerdict` |
| Lockstep | Peers run the same simulation and exchange only commands and hashes | `mow::net::LockstepSession` |
| Lobby | What two players agree on before either builds the world: names, map size, order delay and Ready. Nothing in it enters the simulation | `mow::net::Lobby` (`net/include/mow/net/lobby.hpp`) |
| Network match | A two-player lockstep match as the bridge runs it: orders, ticks, speed lock, handshake, desync, time limits | `bridge::NetMatch` (`src/bridge/net_match.hpp`), `bridge::Session` |
| Tick gate | What the frame clock asks for each tick when a tick may have to wait | `bridge::TickGate` |
| Observer (intelligence) | A side whose last-known records of other sides' units are kept; one, or both players of a network match | `Simulation::track_players_intelligence`, `intelligence_records` |
| Frame clock | Turns real time into whole ticks, outside the simulation | `bridge::FrameClock` |
| Snapshot | A copy of what the view draws, taken once a tick and blended between the last two | `bridge::SnapshotHistory` (`src/bridge/snapshot.hpp`). `SimulationState` is a different thing: every placed entity's figures, for tools and tests |
| Set-up path | How a host puts a world together before its first tick; refused after it | `WorldSetup` (`sim/src/simulation/world_setup.hpp`). |
| Debug bridge | The bridge methods that change a world directly, off unless a run asks at start-up | `src/bridge/debug_mode.hpp`; the `DEBUG` class in `gdextension/bridge_methods.txt`. |
| Waiting build | A build in an engineer's list, or ordered and not yet run; a new structure may not overlap one | `Simulation::resolve_structure_site`, `EngineerBuilds` (`ecs/components/orders.hpp`). |
| Definitions | The data files as plain structs | `DefinitionSource` (`data/definition_source.hpp`), `src/content/` |
| Balance figures | Numbers that tune the rules, in `data/balance.json` | `BalanceRules`, `balance_rules()` |
| Content hash | One hash of the loaded definitions, for peers to compare | `content::match_content_hash` |
| Scenario, world build | The authored start of a match, and the fixed-order construction of the first world | `ScenarioDefinition`, `Simulation::build_world` |
| Layout | The villages, public roads, village power feeders and civilian buildings generated from a seed. A road joins two places only where the way round is much longer; a village is a main street, with back streets and a cross street if it needs them, and buildings in rows facing them | `LayoutDefinition`, `LayoutState`, `simulation/world_layout.cpp`; numbers in `data/scenarios/*/layout.json` and `settlements.json` |
| Fixed, Amount, Angle | The rules' numbers: lengths and speeds; quantities in millionths; binary angles | `mow::sim` (`sim/include/mow/sim/`) |
| Kept single rounding | `float` rounding reproduced in whole numbers because outcomes depend on it | `legacy::Single`, `legacy::held` |

## The game

| Term | Meaning | Code |
|---|---|---|
| Side, faction | One of three factions; today a player is one faction | `FactionId` |
| Command post | A side's base; losing it loses the match | `Simulation::create_faction_base`, `begin_match` |
| Field Engineer | The construction unit; it builds structures, earthworks and roads | `UnitPrototype::construction_unit`, `ENGINEER_BUILD`, `EngineerBuilds` (`ecs/components/orders.hpp`) |
| Build grid | The grid every player structure stands on: each ground nav cell split into `structures.build_cells_per_nav_cell` cells a side, lined up with the nav grid's west and north edges. A site is snapped to it when it is ordered | `construction::BuildGrid`, `snap_structure` (`production/build_grid.hpp`) |
| Build cell | One square of the build grid, 31.25 m on a 40 km theatre. A footprint is rounded up to whole cells: an outpost is 2×2, an airfield 8×24 | `footprint_cells`, `GridFootprint` |
| Earthworks | Levelling uneven ground, over the site's whole cells, before a structure can stand on it. Two sites side by side may not share a height sample while either one's earthworks are pending. The game shows earthmovers on the site while it runs; they are only a picture | `simulation/structure_sites.hpp`, `Terrain::flatten_rect`, `SiteClaim::earthworks_pending`; `godot/project/earthworks_view.gd` |
| Materials | The building and ordering currency; held in stores, extracted at Materials sites | `Material`, `TacticalResources`, `Storage`, `ResourceNode`, `Extractor` |
| Fuel | Shipped in, or taken from civilian and military depots. Nothing on the map produces it | `Fuel`, `FuelShipment`, `FuelCapture` (`simulation/fuel_supply.hpp`) |
| Power | Megawatts delivered over lines from stations to loads; lines can be captured, cut and repaired | `PowerGrid`, `PowerNode`, `PowerLine`, `PowerOrder` |
| Forces by transport | Units are not built in the theatre: they arrive by air, road, rail, parachute or sea | `Simulation::InboundForce`, `GroundTransport`, `TransportRoute`, `simulation/transport_timing.hpp` |
| Paradrop | A group dropped from a cargo aircraft onto seen ground | `issue_paradrop_command` |
| Port | A coastal site for sea cargo and warships; it can be captured, damaged and rebuilt | `PortNetwork`, `Port` |
| Reinforcement delivery | The older single delivery package anchored to the first airfield | `ReinforcementDelivery`, `DeliveryRule` |
| Control point | A point two sides contest for a timed battle | `ControlPointBattle` |
| Key sites | A second way to win: hold a number of resource sites long enough | `configure_key_site_victory` |
| Forward operating base | An installation assembled in the field | `InstallationType`, `install_fob` |
| Road, off-road wear | Roads speed ground units; driving elsewhere wears them | `RoadNetwork`, `RoadSegment`, `OffRoadSettings` |
| Recon flight | An aircraft that flies a plan: in, loiter, out | `ReconFlight` |
| Ferry flight | An aircraft flown in to land and park at an airfield | `FerryFlight`, `AirfieldApproach` |
| Visible, radar contact, last known | Seen now; detected but not identified; remembered from earlier | `VisionMap`, `Simulation::radar_contacts`, `Sighting` |
| Radio event | A spoken or written alert to one side. Presentation only | `RadioEvent` |
| Doctrine, difficulty | The AI's style (balanced, swarm, turtle, tech and so on, from data) and how well it is played; neither gives resources or sight | `AIDoctrine`, `AIDifficulty`, `data/ai_doctrines.json` |
