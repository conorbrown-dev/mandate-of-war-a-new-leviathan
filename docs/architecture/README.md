# Architecture

The architecture as the code on branch `arch-ecs-restructure` has it, checked
against the source on 2026-11-28 (networking again on 2026-11-30, step R4; dead code, test status and gaps in step R5). The rules the code is meant to meet are in
`CLAUDE.md`. Where the code does not meet them, this file says so: see
[Where the code does not yet meet the rules](#where-the-code-does-not-yet-meet-the-rules).

**In short:** the rules run in a deterministic C++ simulation that builds and
tests with no Godot, and a match can be hashed, saved, replayed and compared
across compilers. The restructure is not complete as `CLAUDE.md` describes the
target: the AI and a few resources are still classes that hold their rules and
much state is in ordered tables rather than components. The game can play a two-player lockstep
match from developer tools, but has no multiplayer menu and its view plays one
side only ([Multiplayer](#multiplayer)).

Related: `audit.md` (what was wrong at the start, with each finding's status),
`migration-plan.md` (each step and what is left), `../glossary.md` (words),
`scenario-format.md` (scenario data).

## Layers

| Layer (name in `CLAUDE.md`) | Folders | CMake targets | May use |
|---|---|---|---|
| Simulation core (`mow_sim`) | `sim/include/mow/sim/`, `sim/src/{fixed,amount,trig,trig_tables,sha256}.cpp` | `mow_sim` | standard library |
| Rules (also `mow_sim`) | `sim/src/<module>/` | `mow_sim_legacy` | `mow_sim` |
| Content (`mow_content`) | `src/content/`, `src/content_id/`, `src/mod/`, `src/map/`, `src/stats/` | `rts_content` | the simulation |
| Bridge, no Godot (`mow_bridge`) | `src/bridge/` | `rts_bridge_core` | the simulation, content, `mow_net`, sockets |
| Bridge, Godot (`mow_bridge`) | `gdextension/gd_extension.cpp` | `rts_gdextension` | bridge core, content, network, simulation, godot-cpp |
| Lockstep (`mow_net`) | `net/include/mow/net/`, `net/src/` | `mow_net` | the simulation |
| Sockets (TCP only) | `src/network/` | `rts_network` | `mow_net` |
| Older replay container, unused by the game | `src/replay/` | `rts_replay` | the simulation |
| Edge conversions | `src/edge/` (headers only) | none | the simulation |
| Godot project | `godot/project/` | none | the extension |
| Tools, tests, benchmarks | `tools/`, `tests/`, `sim/tests/`, `benchmark/` | `mow_runner`, `rts_layout_dump`, the test and benchmark programs | what they test |

`rts_simulation` is an interface target (the two simulation libraries plus the
`src/` include path), kept so that older target names link. The module folders in
`sim/src/` are `ai`, `combat`, `data`, `ecs`, `logistics`, `network` (the command,
its byte codec and the handshake record), `pathfinding`, `production`
(building ground, engineer builds, construction, queueing and the requisition
system), `spatial`, `util`, and, made in step R3a, `economy`,
`environment` (roads, power, ports), `fog_of_war`, `match`, `movement`,
`territory`, `transport`, `units`. `simulation` keeps the facade, the schedule,
the world-state structs, world building, saves, replays and the older classes for
terrain, roads, power, ports, control points and reinforcement delivery.

There is no separate replay-runner or determinism program: `tools/mow_runner`
and the test programs do both.

### Dependency direction and how it is enforced

Dependencies point inward. For the simulation this is enforced three ways:

1. `sim/CMakeLists.txt` is a project of its own (`cmake -S sim -B build-sim`)
   that fetches nothing. The root `CMakeLists.txt` adds it before it fetches
   godot-cpp.
2. CTest `sim_cannot_include_godot` compiles a file that includes a godot-cpp
   header and must fail (`sim_negative_control` is its positive control).
3. `tools/check_sim_purity.py` (CTest `sim_purity`) rejects Godot names, banned
   headers and tokens, and any include of an outer-layer header under `sim/`.
   CTest `net_purity` runs the same check over `net/` with no allowlist.

Only `gdextension/gd_extension.cpp` includes godot-cpp. Between the outer layers
the direction rests on `target_link_libraries` and review only: `rts_content`,
`rts_bridge_core`, `rts_network` and `rts_replay` all have the whole of `src/` on
their include path, so a wrong header include compiles.

## The tick

- One tick is `Simulation::step()` (`sim/src/simulation/simulation.cpp`). It takes
  no time argument. There are 20 ticks a second
  (`mow::sim::kTicksPerSecond`, `sim/include/mow/sim/ticks.hpp`).
- The order of systems is `kSchedule` in `sim/src/simulation/schedule.cpp`;
  `tests/test_schedule.cpp` pins it. `Simulation::run_system`
  (`simulation.cpp`) is a switch with no default over the ids.
- The 43 systems, in order: `advance_tick`, `feed_playback`,
  `process_commands`, `contact_grid`, `movement`,
  `separation`, `engineer_builds`, `combat`, `casualties`, `roads`, `territory`,
  `control_points`, `reinforcements`, `site_captures`, `fuel_depot_captures`,
  `fuel_shipments`, `power_work`, `power_grid`, `port_control`, `port_repairs`,
  `port_facilities`, `recon_flights`, `ferry_flights`, `air_discipline`,
  `match_result`, `vision_refresh`, `player_intelligence`, `return_legs`,
  `logistics`, `safe_return_check`, `grounded_aircraft`, `aircraft_crashes`,
  `unit_slots`, `production`, `requisition`, `harvest`, `construction`,
  `deliveries`, `ai`, `match_record`. Step R3a split the old
  `prediction`, `combat`, `fuel_supply`, `power_grid`, `ports`, `logistics` and
  `economy` entries into consecutive systems doing the same work in the same order.
- Most systems are a free function in a `*_system.cpp` file of its module. Each
  is handed the state it reads and writes, as arguments or as a struct that names
  them (`simulation/world.hpp` lists the world's resources). No system takes the
  whole `Simulation`.
  Exceptions:
  - `ai` is one call into `AIManager`, which is bound to an `AiPlayer`
    (`ai/ai_player.hpp`): the questions it may ask, all const, and the orders a
    player gives. `simulation/simulation_ai_player.cpp` answers them from the
    match. The interface does not enforce fog of war on component reads: that is
    `AIManager`'s own code.
  - `process_commands` is command application,
    members of the facade (`command_application.cpp`).
  - `safe_return_check` asks `air::estimate_safe_return` about each aircraft,
    `requisition` is `construction::requisition_system`, and `ai` is one call into
    `AIManager` (its state is in the world); `advance_tick` is one line.
  - `combat` runs `combat::resolve_fire` and `combat::shell_system`, given a
    `CombatPass` each time: the sight view (while sight is on) and where shots and
    hits are told to the view.
- `movement`, `separation`, `ferry_flights` and `deliveries` are still long
  functions: each does one pass whose steps interleave per unit.
- `Simulation` is a facade over the world. `simulation.cpp` has the lifecycle,
  `step` and the dispatch; beside it are `command_application.cpp`,
  `command_validation.cpp`, `command_issue.cpp` (issuers and refusals),
  `simulation_queries.cpp`, `simulation_setup.cpp`, `simulation_facade.cpp` (short
  forwards into the modules, which hold the unit orders: patrol, defend, return,
  forward base, requisition) and `world_access.cpp` (which state each module's
  struct holds).
- Real time becomes ticks outside the simulation, in `bridge::FrameClock`
  (`src/bridge/frame_clock.cpp`): it accumulates frame time, clamps a stall,
  caps ticks per frame and owns the game speed. `bridge::SnapshotHistory`
  (`src/bridge/snapshot.cpp`) captures the world for the view and blends the last
  two captures. `bridge::Session` joins them to command submission.
  (`Skirmish::update` is a second, older driver: see below.)

## Commands

A command is an `InputCommand` (`sim/src/network/types.hpp`): tick, entity,
player, type (`CommandType`), two 16-bit positions and a 32-bit `extra`. The
position scale is 100 steps a metre in a theatre of 327 m or less and 1 in a
larger one. An order names each of its units with a command of its own, and
one submission holds at most 4,096 (`MAX_COMMANDS_PER_TICK`); a larger order is
refused whole.

`Simulation::submit_commands` and the `issue_*` functions queue commands for the
next tick; `validate_command` judges them when queued and again when the tick
runs them, and the rules behind a
structure, road or similar order are applied again then. A refused command
changes nothing. The AI orders
units through the same `issue_*` functions. The AI is not recorded in replays,
because it runs again identically from the same start.

### The order sink

Every issuer reaches the queue through `Simulation::submit_commands`. A host may
set an **order sink** there (`set_order_sink`): the host's orders are then handed
to the sink and not queued. A network match uses it to give every order to its
lockstep session, and `encode_orders` uses it to build the commands an order
would queue without queuing them. Orders given while `step()` walks the schedule
(the AI's) never go to the sink. With no sink, nothing is different.

### Ways a host changes the world other than by command

**During a match the game changes the world only by command.** What else a host
can do:

- **World set-up, before the first tick.** `WorldSetup`
  (`sim/src/simulation/world_setup.hpp`) is the path: `build` (which is
  `Simulation::build_world`), `new_world`, and for a world put together by hand
  navigation cells, water rules, intelligence tracking, resource nodes, bases,
  units, airfield and naval base, an aircraft's tank, the AI's side and
  objective, switching the AI off and feeding a recording. `content::start_world`,
  replay playback, `Skirmish` and `ModManager::spawn_generated_unit` use it. Once
  a tick has run every change on it is refused; `build_world` and `new_world`
  also refuse to replace a match that is under way (running, with a tick run).
- **Session control:** `start`, `stop`, `reset`, `step` (the frame clock and
  `Skirmish::update`) and `read_full_state` (loading a save). The bridge's
  `scenario_start` and `skirmish_load` end a match under way and start the next;
  they replace a match, they cannot edit one.
- **Commands already issued:** `queue_received_commands` puts them in the queue
  for the next tick, past the order sink. The lockstep session uses it for the
  agreed orders and `Skirmish::replay` for the recording it checks on a world of
  its own; `tools/check_bridge_methods.py` keeps it from the bridge.
- **Debug bridge methods.** 14 of the 117 bound methods are `DEBUG` (all refused
  during a network match): they change
  the world directly and a replay does not contain them. They do nothing unless
  the run asked for them when the extension started (default: no; see
  `src/bridge/debug_mode.hpp`): `MANDATE_DEBUG_BRIDGE=1`, the user argument
  `--mandate-debug-bridge`, a developer script run with `--script` (`test.gd`,
  `test_*`, `capture_*`, `demo_*`, `profile_*`, `validation/`), a gameplay
  validation run (`MANDATE_VALIDATION_SCENARIO`), or `main.gd`'s developer start
  modes (`RTS_CONTROL_POINT_SKIRMISH=1`, `RTS_REINFORCEMENT_DELIVERY_SMOKE=1`,
  `RTS_PROFILE_FRAMES`). `tools/check_bridge_methods.py` requires the guard as
  each one's first line, limits which GDScript files may call them and stops
  their number rising. `BYPASS` is 0.
- **Not rules state:** `note_fuel_supply_reason` (HUD text),
  `record_external_action` and `set_match_record_info` (the match record).
- **Host wiring:** the order sink and the tick and system observers, which change
  no state.

**C++ holds hosts to this.** `Simulation`'s direct writes (`create_unit`,
`destroy_unit`, the direct orders, the set-up calls and the rest) are private,
and every manager, grid and resource it hands out is `const`. Three friends reach
past that:

- `WorldSetup`, which refuses once a tick has run;
- `SimulationTestAccess` (`tests/support/simulation_test_access.hpp`):
  `test_access(sim)` stages and changes worlds for the tests and benchmarks;
- `SimulationDebugAccess` (`src/bridge/debug_access.hpp`): `debug_world(sim)`,
  used by the extension's `DEBUG` methods, behind their guard, and by
  `mow_netplay --tamper-at`, which makes a deliberate fault.

(Two further friends are test probes of the world's resource list.) The compiler
refuses a host that writes directly: `tests/test_host_access.cpp` asks of each
member whether it can be called on a `Simulation` (no) and on the test seam (yes,
so that a badly put question cannot pass). Since any file could include a seam's
header, `tools/check_host_access.py` (CTests `host_write_access` and its
self-test) says which files may name each seam, fixes the list of friends,
refuses a production include of a tests folder and a tests folder on an include
path; `check_bridge_methods.py` refuses `debug_world()` outside a `DEBUG` method.
It reads text: it does not stop a deliberate `const_cast`, or a macro that builds
a name.

**Asking changes nothing.** In a network match one machine alone checks an order,
previews it and fills its menus, so no question a host can ask between ticks may
write saved or hashed state. One did until R7: `validate_command`, asked of a
ship's `RETURN` (also through the issuers, for an order then refused or handed to
the order sink), filled the nearest-naval-base cache, and the two peers parted.
Now only the tick's judgement of a command it is applying
(`check_applied_command`) remembers a lookup; a question reads the cache and
writes nothing (`air::peek_nearest_recovery_facility`).
`tests/test_query_purity.cpp` asks every public const method of `Simulation`,
every issuer in front of an order sink, the bridge's snapshot and what the build
catalog calls, and compares the hash and the save bytes; a second test there
fails for a public const method or issuer the file does not name (it reads text:
it does not see that the call is made, or a new free function a host could call).
The flow-field cache that route questions fill is neither saved nor hashed.

**The older "native skirmish" match** is still there.
`godot/project/native_skirmish.gd`, a button on the main menu, calls
`skirmish_load`. `rts::Skirmish` (`src/content/skirmish.cpp`) sets its world up
through `WorldSetup` and takes orders as commands, but duplicates the main path:
its own scenario format and reader (not `scenario_loader` and `build_world`), its
own float frame accumulator (`Skirmish::update(float)`, not `FrameClock`), its
own match end rule (command post lost, or 20,000 ticks, not `begin_match`), its
own checksum (not `full_state_hash`), content digest (not `content_hash`), replay
format `G08R2` (not `MOWR`), match history (`StatsManager`, not `MatchRecord`),
its own bridge methods (`skirmish_*`) and state dictionary, and a second 2D view.
Its end rule is a game rule outside the simulation. Whether it stays is the
user's decision. The bridge's `scenario_start` builds a scenario with
`load_scenario` and `WorldSetup::build`, not through `content::start_world`.

**Structure sites** are decided in the simulation.
`Simulation::resolve_structure_site` answers where an order for a click goes
(refused, as clicked, or moved within the click's tolerance), the same
waiting-build rule is part of `engineer_build_refusal`, and it is applied again
when the `ENGINEER_BUILD` command runs. `main.gd` only says how inexact a click
is at its zoom.

## The ECS and where state lives

- An entity is a `uint32_t` id (`sim/src/ecs/entity.hpp`); a match does not reuse
  ids, and `start()` begins again at 1. Ids have no generation. The plan's
  index-and-generation ids with lowest-free reuse (its section 3) were not built:
  on 2026-11-30 the user decided to keep the current ids, an accepted difference
  from the plan.
- **`start()` begins a clean match.** Every resource gets a new world's value.
  Kept is what a host sets up before a start: the theatre, the ground's heights,
  the navigation cells, the command position scale and the unit cap override (also
  the order sink and the presentation event numbers). So a `Simulation` that has
  played a match, given the same set-up and commands as a new one, hashes alike on
  every tick (`tests/test_world_reuse.cpp`, which walks the resource list).
  Because heights and cells count as set-up, a host that does **not** set them up
  again keeps what the last match levelled and closed: `build_world` sets both up
  (when the scenario names a heightfield, as the shipped one does);
  `WorldSetup::new_world` reloads heights only if it is given a path and never
  resizes or reopens the grids.
- Components are plain structs in paged arrays with a 64-bit mask per entity and
  one presence bit per entity in each type's pages
  (`sim/src/ecs/component_manager.hpp`). A component larger than 512 bytes
  (`FerryFlight`) is held in a block of its own. A type's number is its place in
  the one list of `ecs/component_types.hpp`; a type not in it does not compile.
- `view<A, B>()` walks ascending ids, `view<A, B>(order)` filters a given list in
  its order; neither makes a list. A walk goes on to the next entity that has the
  components when it gets there. `BasicCommandBuffer`
  (`ecs/command_buffer.hpp`) queues create, destroy, add and remove and applies
  them in queue order; the flight and engineer-build systems use it. `entities_with`
  still returns a vector; the rules no longer call it each tick.
- Standing movement orders and flight plans are components
  (`ecs/components/orders.hpp`). `ReconFlight` and `EngineerBuilds` outlive their
  entity until their system's next run (`outlives_entity`).
- So are combat's `PendingFire` and `AttackOrder`, logistics' `FlightDeckOperations`
  (on the facility) and `SafeReturnCacheEntry` (on the aircraft), and territory's
  `UnitCapabilities`. All outlive their entity: each is taken off only where its
  module takes it off (a flight deck and a capability list last the match). A save
  writes each as a table in its module's section, where it was; a load places them
  once the component section is read.
- **All match state is one `MatchWorld`** (`simulation/world.hpp`): the components
  and the resources of one list, `MOW_WORLD_RESOURCES`, each marked Saved,
  Derived, Presentation, Host or Record.
  `tests/test_world_resources.cpp` fails for a listed resource without a case, a
  Saved one the hash does not see or a load does not restore, and an unsaved one
  the hash does see. It cannot see a member added to `Simulation` itself, or one
  added to a resource and not to its writer.
- Combat, logistics, production, the economy, requisitions and territory are
  functions that take the state they work on (`ProductionState`,
  `LogisticsState`, `ProjectileState`, `RequisitionState`, `TerritoryState`, the
  components). `AIManager` is still a class, bound to `AiState`. The one buffer
  outside the world is the fire pass's `combat::TargetIndex`, scratch rebuilt by
  each pass that fires. Tests that run a piece of one of these by itself use the
  fixtures in `tests/support/` (`CombatRig`, `LogisticsRig` and the like), which
  only pass their state on.
- **Not everything is a component.** Production (stores, lines, extractors,
  sites) and AI state are ordered tables; so are sightings, remembered
  intelligence, the facility lookup cache, requisitions and the errand lists. Terrain, power, port,
  road, control-point, delivery, spatial and pathfinding classes are
  resources with private fields; territory is a plain struct. The errand lists (`FuelState::captures`,
  `SiteState::captures`, `PowerWorkState::tasks`) are ordered **as the errands were
  given**, which decides who holds a place two units reach on one tick
  (`tests/test_errand_order.cpp`).
- All of it that decides anything is written by `Simulation::write_full_state`
  (`sim/src/simulation/simulation_state.cpp`, `manager_state.cpp`,
  `component_state.cpp`). Both files list what is left out and why (presentation
  events and HUD text, the match record, the playback script, the flow-field
  cache, diagnostics, sampled terrain heights outside a short window).
- Each component has a hand-written codec. A test fails if a component *type* is
  unknown to the writer. A *field* added to a struct and to neither its codec nor
  the test is not caught.

## Numbers

| Kind | Type | File |
|---|---|---|
| Positions, speeds, distances | `mow::sim::Fixed` (signed 64-bit, 16 fraction bits) | `sim/include/mow/sim/fixed.hpp` |
| Materials, fuel, supplies, costs, health, damage | `mow::sim::Amount` (whole millionths) | `sim/include/mow/sim/amount.hpp` |
| Timers and progress | whole ticks | `sim/include/mow/sim/ticks.hpp` |
| Headings and trigonometry | binary `mow::sim::Angle`, generated tables | `sim/include/mow/sim/trig.hpp` |
| Random numbers | `mow::sim::Pcg32` | `sim/include/mow/sim/rng.hpp` |

The only user of `Pcg32` is the world layout generator
(`sim/src/simulation/world_layout.cpp`); the streams are made from the layout
seed while the world is built, so no running generator state exists to save.

**Kept single-precision roundings.** Some outcomes were defined by `float`
rounding. They are now reproduced in whole numbers by `legacy::Single`
(`sim/src/simulation/legacy_single.hpp`), `legacy::held` (`legacy_float.hpp`) and
`single_*` helpers, so they are the same on every compiler. They decide:
transport, drop, voyage and fuel-shipment ticks; command position encoding and
the AI places that must match it; movement step ends, the leg home, aircraft
approach and taxi; weapon reloads, first-shot delays, aim points and shell paths;
build, earthworks, road and line-repair times; control point capture; AI times
and closing distance; fuel-reserve and air-discipline timing; sight-grid heights;
and the generated village and building places. The user chose to keep these
outcomes. Removing one is a rule change. `sim/purity_allowlist.txt` lists every
use with a reason and a count that may only fall.

No other floating point is left in `sim/` except `<cstdio>` in
`sim/src/util/host_io.cpp` for log formatting (step R4 removed the old snapshot
and float command codec). The check passes with 372 allowlisted occurrences, most
of them the kept roundings. The check reads text, not types.

Outside the simulation floating point is used freely. `src/edge/numbers.hpp`
(`rts::edge`) converts, with forms that refuse NaN, infinity and out-of-range
values; `src/bridge/arguments.hpp` and `orders.hpp` check the engine's numbers.

## Data and content

- The simulation declares `DefinitionSource`
  (`sim/src/data/definition_source.hpp`) and receives plain structs.
  `rts_content` implements it (`src/content/definitions.cpp` and the `*_data.cpp`
  readers); numbers are read from decimal text in whole numbers
  (`src/content/json/decimal.cpp`). Answers other than heightfields are kept for
  the life of the process.
- Files: `data/balance.json` (balance figures, declared in
  `sim/src/data/balance_rules.hpp`), `unit_faction_stats.json`,
  `research_projects.json`, `ai_doctrines.json`, `road_network.json`,
  `off_road.json`, and `data/scenarios/broken_strait/` (`scenario.json`,
  `sites.json`, `layout.json`, `settlements.json`). The scenario's terrain and
  power grid are still under `godot/project/scenarios/`, which also holds the
  older scenario JSON the view reads; a test compares the two worlds built.
- `sim/src/util/host_io.hpp` is the older interface for files and logging. The
  rules use it for logging only; hosts use its `data_path`.
- **Content hash** (`src/content/content_hash.{hpp,cpp}`): SHA-256 over every
  field of the loaded definitions, the scenario, heightfield and loaded mods.
  `mow_runner --content-hash` prints it. A network match compares the hash of the
  scenario as the bridge built it (`bridge::make_match_identity`) in its
  handshake. Saves and replays do not record it.
- **Balance figures** are all in the data files, as far as this list's last
  review found. **Still hardcoded in code**, as algorithm constants, geometry or
  format defaults: cell and grid sizes and limits (navigation, sight, the target
  and lookup cells); caching and tolerance figures (the 25 m safe-return reuse
  distance, the 0.5 m smallest blast and 1 mm slack of a shell, the 30 m
  half-size of a structure kind with no footprint); search and placement patterns
  (landing, unloading, drop retries, airfield sampling, spawn offsets, rally
  spacing); airfield approach and taxi geometry, which affects timing; the
  defaults of optional scenario and layout fields; timings of what is only
  reported (201 ticks of contact freshness, 100 to staleness, 600 for a radio air
  threat); the weapon shape the mod loader gives a unit; and `Skirmish`'s own end
  rule. Moving any into `data/` changes the content hash, which
  `tests/golden/scripted_match.hashes` records, so it needs that golden
  re-recorded in the same commit.

## Hashes, saves and replays

- `Simulation::full_state_hash()` is FNV-1a 64 of `write_full_state`. `state_hash()`
  is an older partial hash that the match record samples. One full hash took about
  9 ms in the Broken Strait measurement recorded in step S26 (MSVC Release).
- **Saves** (`sim/src/simulation/save_game.{hpp,cpp}`, files through
  `src/content/save_file.cpp`): magic `MOWS`, **version 30**, tick, length,
  checksum, state. Other versions are refused. Loading is all or nothing.
- **Replays** (`sim/src/simulation/replay_file.{hpp,cpp}`,
  `src/content/match_replay.cpp`): magic `MOWR`, **version 30**: setup, every order
  not from the AI, the final hash and a checkpoint every 100 ticks.
- **Not recorded:** the content (no hash in either file), the AI's orders, and
  anything done by a debug or direct call. A match where a person and the AI share
  a faction is not supported. There is no migration from older versions.
- **The game does not use these formats.** The bridge binds no save or load; the
  only replay it binds is `Skirmish`'s `G08R2`. `tools/mow_runner` is the user of
  `MOWS` and `MOWR`. The game writes a JSON match record
  (`sim/src/simulation/match_record.cpp`, format version 1).
  `src/replay/` keeps the reader and writer of an older container; nothing but
  tests uses them (the recorder that filled it with snapshots went in R4).

## Determinism and safety checks

| Check | Where |
|---|---|
| Same seed and commands twice, hash after every tick | `tests/test_determinism.cpp` (in `rts_integration_tests`) |
| Save and load round trip, replay | `tests/test_full_state_roundtrip.cpp`, `test_save_game.cpp`, `test_replay_game.cpp`, CTest `runner_end_to_end` |
| A reused simulation hashes as a new one | `tests/test_world_reuse.cpp` |
| Systems without another test, each in a tiny world | `tests/test_systems.cpp` |
| Cross-platform golden | `tests/golden/scripted_match.hashes`; CTests `scripted_golden`, `scripted_golden_survives_save_and_load`, `scripted_golden_detects_a_change` |
| The native skirmish and a bare battle, across compilers | `tests/golden/skirmish_match.hashes`; CTests `skirmish_golden`, `skirmish_golden_detects_a_change` (`tests/skirmish_golden.cpp`) |
| Reader mutation tests | `tests/reader_mutations.cpp`; CTest `reader_mutations` |
| A network match: two bridge cores, and two processes | `tests/test_bridge_network.cpp`, CTest `netplay_two_processes` |
| No order can go round a network match | CTest `bridge_methods_classified` (`tools/check_bridge_methods.py`) |
| Banned tokens | CTests `sim_purity`, `sim_purity_self_test`, `net_purity` |
| Trig tables unchanged | `sim_trig_tables_current` |
| `log_message` refuses `Fixed` and `Amount` | `sim_cannot_log_fixed`, `sim_cannot_log_amount` |
| Bridge methods classified | `bridge_methods_classified` and its self-test |
| Equal-budget faction balance | `faction_balance` |

**Three golden files.** `scripted_match.hashes` (40 km Broken Strait matches) and
`skirmish_match.hashes` (the 320 m native skirmish: its AI match, a scripted
assault, its aircraft and paid naval resupply; and a battle on a bare
`Simulation`) must match on every compiler and system. Both record
`full_state_hash()`; the second also records `Skirmish::checksum()`, which native
skirmish replays are checked against. Step S27 records the first as
byte-identical from MSVC and GCC 13, and step R8 both. Clang, macOS and ARM have
not been tried. The older `tests/golden/legacy-msvc-windows.txt` (CTest
`legacy_golden`) has a recording for MSVC only and shows as Skipped elsewhere. It
failed from S24b-3 2B to R7, because later steps changed what its checksum reads;
on 2026-11-30 the user decided to record it again (R8): final tick, entities and
result are the same in all four of its matches.

**Sanitizers.** `-DMOW_SANITIZE=ON` (`sim/cmake/mow_sanitizers.cmake`): ASan on
MSVC, ASan and UBSan on GCC and Clang, without the Godot bridge. S27 records MSVC
ASan and GCC ASan+UBSan clean; the GCC run passed the flags through a script, so
the CMake GCC and Clang path was not verified there.

**Mutation tests** damage saves, replays, commands, lockstep messages and the
older replay reader. They are random, so a hand-made save may still
reach a state the loader should refuse, and a save is not signed.

**Godot scenarios.** In step R5 (2026-11-30) the validation scenarios
(`tools/validate.py`) were run on a build of the commit the restructure started
from (`2a20c20`) and on this branch: the same ones passed, and the same four
failed on both. In R8, by the user's decision, those four were fixed.
`reinforcement_delivery_smoke` and `airfield_fighter_ferry` put their airfield on
the command post, which claims its ground (commit `565c222`); it now stands 175 m
to the west. The ferry also expected the fighter to stop on the runway, though
ferried fighters have taxied to an apron slot since `1c12588`; its flight limits
are unchanged and the taxi has checks of its own. It has a longer deadline in
`tools/validate.py` (about 170 s). `road_construction` expected a map with no
roads (public roads came with `9d3bf66`). Two of them also now step one tick after
an order, and reinforcement one after the airfield completes: the recorded delays
of S12c and S12j. `build_menu_hover` found no descriptions for the nine infantry
formations; they are written now. One thing seen and left as it is: at each of
the three corners of its taxi route a taxiing fighter turns 90 degrees within one
tick. "Resources still in use at exit" appears now and then on both builds.

## Multiplayer

`net/` (`mow_net`) has a versioned, bounds-checked wire format, a `Transport`
interface, an in-memory `LoopbackLink` and `LockstepSession` (input delay, one
batch per player per tick, full-state hash checkpoints, a desync report naming
the tick, a handshake with build, setting, content hash and starting state).
`src/network/tcp_link.cpp` adapts the TCP stream to `Transport`; it can connect
and accept without blocking.

**The bridge plays a two-player match over it** (`src/bridge/net_match.hpp`,
reached through `bridge::Session`; bridge methods `net_host`, `net_join`,
`net_status`, `net_leave`, `state_hash`). Both machines first build the same
world with `scenario_start`; then one hosts (player 0) and one joins (player 1),
before any tick. While the match is attached:

- **Orders.** The order sink gives every host order to the session. They run
  `input_delay` ticks later (3 by default) on both machines. An order is refused
  while connecting, after the match has stopped, and for the other side's units.
  All 20 `COMMAND` bridge methods and `Skirmish`'s end in a `Simulation` issuer.
  `check_bridge_methods.py` fails if a bridge method could go round the session:
  a `COMMAND` method that reaches no issuer, any method but a `DEBUG` one calling
  a direct mutator, bridge code touching the queue, the sink or `step()`, an
  issuer that skips `submit_commands`, or another writer of the queue. It reads
  text, so a mutator not on its list would pass it.
- **Ticks and speed.** The frame clock asks the match for each tick (`TickGate`);
  a tick runs only when both players' batches are here. Speed is locked at 1.
  `skirmish_update`, `skirmish_verify_replay` and every `DEBUG` method do nothing.
- **Settings that are state.** The AI is switched off when its side (the
  scenario's second) is a player's, which also stops its scripted assault; both
  players' intelligence records are kept (`track_players_intelligence`).
- **Handshake.** Build identity (`kNetworkBuildVersion`, made by the build from
  every source file of `sim/include`, `sim/src` and `net/`:
  `sim/cmake/mow_build_identity.cmake`), save format
  version, command protocol version, scenario id, content hash of the scenario as
  built, visual pack, players, input delay, hash interval, starting tick and
  starting state hash. A difference is refused with a message naming it.
- **Desync.** Full-state hashes are compared every 20 ticks (one hash is about
  9 ms on the shipped map). A difference stops both with the checkpoint's tick.
- **Time limits** (the bridge's; `mow_net` has no clock): 120 s to connect, 180 s
  for the other computer's world to build after a lobby, then 60 s for a
  connected peer that leaves a tick waiting (it was 15 s until a field report
  of a match ended by a 20 s stall of the connection; a match given up cannot
  be rejoined). A frame counts for at most 1 s, so one hitch on this machine
  does not give up the peer. While a tick waits for 2 s or more the view shows
  the wait and the time left (`net_status`: `silent_seconds`,
  `silence_limit_seconds`). When the limit runs out, the message names who, the
  tick, the newest tick the peer's orders had arrived for and how far our own
  had been sent: which way the messages stopped.
- **The command queue** holds 8,192. A player's batch is limited to its share (4,096
  each for two players), so players' orders always fit. If the tick's own
  orders (an AI's) and the batches still do not fit, the match stops before that
  tick with a message; nothing is dropped. With the AI off, as it is for two
  players, this cannot happen through the bridge.
- A match that stopped stays stopped until it is left; leaving stops the world.

**To try it** (this machine only): `mow_netplay --host 51300` and
`mow_netplay --join 51300` (`build/tools/`), or in Godot, run twice:
`godot --headless --path godot/project --script res://demo_network_peer.gd -- --host=51300`
and the same with `--join=51300`. `net_host` takes the local address to listen
on and `net_join` the host's, so two machines would work the same way; that has
not been tried.

**In the game:** MULTIPLAYER on the main menu (`ui/components/multiplayer_menu.gd`):
host or join, then a lobby where the host picks the map size and the order delay,
both press READY and the host starts. The lobby is `mow_net`'s
(`net/include/mow/net/lobby.hpp`, its own messages, nothing of the world); the
bridge holds it (`Session::host_lobby`, `join_lobby`, `begin_network_from_lobby`;
`lobby_*` and `net_start_from_lobby` from Godot). When it has started, both
build the world from its settings and the same connection carries the match; a
slower computer has three minutes to load. A lobby or match that stops says why,
with a way back to the menu.

**Without the menu** (tests and development): start one copy with
`RTS_NET_HOST=<port>` and another with `RTS_NET_JOIN=<address>:<port>`. The host
plays side 0 and the joiner side 1 (`local_side` in `main.gd`); both start at
once, with no assault and no computer opponent. The host listens on this computer
only unless `RTS_NET_LISTEN` names another address. The contract scenario
`netplay_view` plays two such copies against each other, and `side_two` plays the
second side offline.

**Not done, or still assuming one human:**

- No discovery (the old LAN discovery went with the old stack), NAT traversal,
  encryption or authentication: the other player types the host's address, on one
  network or a VPN. The first connection to a host's port takes the only seat.
- No side or faction choice, chat, rematch or reconnecting, and no computer
  opponent in a network match. A player waiting on the other is not shown how
  long is left.
- The scenario's reinforcement-delivery rule belongs to its first side
  (`world_builder.cpp`), so only the host has it; the view offers it only to its
  owner. The match's "player" and "enemy" sides, `match_state`'s
  `key_sites_player` and `key_sites_enemy`, the match record's `player_post` and
  `Skirmish` (side 0, not networkable) are written from side 0's point of view;
  the view turns the match result and key-site figures round for side 1.
- The AI is the scenario's second side only; a match of two humans against an AI
  is not set up (`NetMatch` takes two players; `mow_net` itself takes three).
- **Fog is enforced by the view.** Each lockstep machine holds the whole state,
  and bridge queries answer for whatever side they are asked about.
- During the input delay, previews and refusals do not know about this player's
  orders still in the session (a second build on the same spot is accepted for
  sending and refused when it runs). An accepted order means "sent".
- Intelligence records are kept for at most two sides (one record a unit).

## Where the code does not yet meet the rules

Most important first. The rules themselves are in `CLAUDE.md` and are unchanged.

1. **Host writes** are refused by the compiler since R6
   ([above](#ways-a-host-changes-the-world-other-than-by-command)). Left: the
   friend seams rest on a text check, and `Skirmish` replay and lockstep use
   `queue_received_commands`.
2. **Rules outside the simulation:** `Skirmish`'s end rule in
   `src/content/skirmish.cpp`.
3. **Not fully ECS-shaped.** The component list, views, deferred changes, order
   and table components and the one world are built, and since R6 combat,
   logistics, production, requisitions and territory are functions on explicit
   state. Still classes that hold rules: `AIManager` (it reaches the match only
   through `AiPlayer`, so splitting it would move the same arguments around
   rather than separate anything) and the classes that are their own resource
   (`Terrain`, `RoadNetwork`, `PowerGrid`, `PortNetwork`, `ControlPointBattle`,
   `ReinforcementDelivery`, `Pathfinding`, `VisionMap`, `SpatialGrid`,
   `CommandManager`): each keeps its fields private and its methods keep them
   consistent; what each does to other modules is already a system or an order in
   a module folder. Making their fields public to move the methods out was not
   judged a gain. Command decoding is a switch on `Simulation`. Some system inputs
   are still the whole `ComponentManager` or `ProductionState`, and nothing but
   review checks that a system uses only what it should. (Entity ids have no
   generation: that is the user's decision, an accepted difference from the plan;
   see "The ECS and where state lives".)
4. **The strict flags are only partly checked here.** Every file under
   `sim/src` (both targets) is built with warnings as errors and strict floating
   point (`mow_sim_apply_strict_flags` in `sim/CMakeLists.txt`). `-Wfloat-equal`,
   `-Wdouble-promotion` and `-Wsign-conversion` exist only on GCC and Clang, so
   an MSVC build does not catch what they would; no CI builds with either, and
   Clang has not been tried. The other layers are not held to these flags.
5. **Hot-path storage and allocation.** Much state is in `std::map` and
   `std::set`, not contiguous arrays. Several queries (sight, spatial, entity
   lists for views) still return new vectors. `rules` code was not audited for
   per-tick allocation.
6. **Process-wide state in the simulation:** `runtime_simulation()`, the installed
   host and definition source, and the cached catalogs. The catalogs are not in a
   save.
7. **Content hash:** saves and replays do not carry it.
8. **Constants in code** ([above](#data-and-content)): none known to be a
   balance figure of a match.
9. **Single-precision behaviour is kept** (in whole numbers).
10. **Tests.** `tests/economy/` and `tests/faction/` are
    **not built by any target and are stale**; they are kept, not maintained.
    Step R3c went through the then 43 schedule entries and gave a tiny-world test
    (`tests/test_systems.cpp`) to those that had none of their own; the others are
    covered by their module's tests, many through whole ticks of a small match.
    Coverage was judged by reading, not measured.
11. **Debug tooling:** there is a headless runner and the HUD match clock; no
    state-hash overlay or command-log viewer was found in the game.
12. **View boundary:** older per-unit bridge queries remain beside the batched
    snapshot calls.

Other debts: DDD module names were not applied; mod units get attack damage and range the wrong way round
(`src/mod/mod_manifest.cpp`, kept on purpose here); `update_harvesters` passes a
node id where `extract_resource` expects an extractor id.
