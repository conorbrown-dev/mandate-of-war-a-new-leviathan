# Architecture

The architecture as the code on branch `arch-ecs-restructure` has it, checked
against the source on 2026-11-28. The rules the code is meant to meet are in
`CLAUDE.md`. Where the code does not meet them, this file says so: see
[Where the code does not yet meet the rules](#where-the-code-does-not-yet-meet-the-rules).

**In short:** the rules run in a deterministic C++ simulation that builds and
tests with no Godot, and a match can be hashed, saved, replayed and compared
across compilers. The restructure is not complete as `CLAUDE.md` describes the
target: almost all of the rules are not yet ECS-shaped and are built without the
strict compiler flags, the game still has ways to change the world that are not
commands, and the lockstep library is not used by the game.

Related: `audit.md` (what was wrong at the start, with each finding's status),
`migration-plan.md` (each step and what is left), `../glossary.md` (words),
`scenario-format.md` (scenario data).

## Layers

| Layer (name in `CLAUDE.md`) | Folders | CMake targets | May use |
|---|---|---|---|
| Simulation core (`mow_sim`) | `sim/include/mow/sim/`, `sim/src/{fixed,amount,trig,trig_tables,sha256}.cpp` | `mow_sim` | standard library |
| Rules (also `mow_sim`) | `sim/src/<module>/` | `mow_sim_legacy` | `mow_sim` |
| Content (`mow_content`) | `src/content/`, `src/content_id/`, `src/mod/`, `src/map/`, `src/stats/` | `rts_content` | the simulation |
| Bridge, no Godot (`mow_bridge`) | `src/bridge/` | `rts_bridge_core` | the simulation |
| Bridge, Godot (`mow_bridge`) | `gdextension/gd_extension.cpp` | `rts_gdextension` | bridge core, content, network, simulation, godot-cpp |
| Lockstep (`mow_net`) | `net/include/mow/net/`, `net/src/` | `mow_net` | the simulation |
| Sockets and older networking | `src/network/` | `rts_network` | the simulation, `mow_net` |
| Older replay files | `src/replay/` | `rts_replay` | the simulation |
| Edge conversions | `src/edge/` (headers only) | none | the simulation |
| Godot project | `godot/project/` | none | the extension |
| Tools, tests, benchmarks | `tools/`, `tests/`, `sim/tests/`, `benchmark/` | `mow_runner`, `rts_layout_dump`, the test and benchmark programs | what they test |

`rts_simulation` is an interface target (the two simulation libraries plus the
`src/` include path), kept so that older target names link. The module folders in
`sim/src/` keep their old names: `ai`, `combat`, `data`, `ecs`, `logistics`,
`network` (command types, their byte codec and the old snapshot), `pathfinding`,
`production` (economy and production together), `simulation` (the tick, orders,
world building, fog of war, power, ports, roads, territory, saves, replays),
`spatial`, `util`.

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
  `tests/test_schedule.cpp` pins it. `Simulation::run_system` is a switch with no
  default over the ids.
- The 26 systems, in order: `advance_tick`, `receive_packets`, `feed_playback`,
  `process_network_commands`, `process_commands`, `prediction`,
  `engineer_builds`, `combat`, `roads`, `territory`, `control_points`,
  `reinforcements`, `fuel_supply`, `power_grid`, `ports`, `recon_flights`,
  `ferry_flights`, `air_discipline`, `match_result`, `vision_refresh`,
  `player_intelligence`, `logistics`, `economy`, `ai`, `match_record`,
  `network_update`.
- A "system" here is mostly a member function of `Simulation` or a call into a
  manager. `prediction`, `combat`, `logistics` and `economy` are large phases
  that were not split.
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
larger one. At most 256 commands are queued at a time per submission
(`MAX_COMMANDS_PER_TICK`).

`Simulation::submit_commands` and the `issue_*` functions queue commands for the
next tick; `validate_command` judges them when queued and again when the tick
runs them (from the local queue or a network port), and the rules behind a
structure, road or similar order are applied again then. A refused command
changes nothing. The AI orders
units through the same `issue_*` functions. The AI is not recorded in replays,
because it runs again identically from the same start.

### Ways a host still changes the world other than by command

**Commands are not yet the only way to change the simulation.**

- **C++ has no barrier.** `Simulation` is one public class (`simulation.hpp`,
  about 850 lines). It exposes writable references to its managers and stores
  (`component_manager()`, `production_manager()`, `logistics_manager()`,
  `pathfinding()`, `terrain()`, `power_grid()`, `port_network()`,
  `ai_manager()`, `order_state()` and others) and many direct mutators
  (`create_unit`, `destroy_unit`, `move_unit`, `queue_faction_unit` and others).
  Only the Godot bridge is checked.
- **Bridge debug methods.** `gdextension/bridge_methods.txt` classifies all 112
  bound methods; 15 are `DEBUG`: they change the world directly, are not in a
  replay as commands, and are bound in every build.
  `tools/check_bridge_methods.py` limits which GDScript files may call them and
  stops their number rising. `BYPASS` is 0. `godot/project/main.gd` itself calls
  some in non-default modes: the scale profile (`create_unit`,
  `move_units_formation`), the control-point start mode
  (`control_point_battle_begin`, `create_unit_with_type`) and the
  reinforcement-delivery smoke mode (`reinforcement_delivery_set_resources`).
  `_spawn_faction_units` there also calls `create_unit_with_type`; its only
  caller, `_spawn_skirmish_units`, is not called.
- **The older "native skirmish" match.** `godot/project/native_skirmish.gd`, a
  button on the main menu, calls `skirmish_load`. `rts::Skirmish`
  (`src/content/skirmish.cpp`) then builds the world with direct calls (navigation
  cells, resource nodes, bases, units, airbase) and **writes a component
  directly** (`aircraft->fuel`). It also has its own float frame accumulator
  (`Skirmish::update(float)`), its own match end rule (command post lost, or
  20,000 ticks), its own checksum and its own replay format (`G08R2`). This is a
  game rule and a tick driver outside the simulation.
- **World set-up** goes through `Simulation::build_world`
  (`sim/src/simulation/world_builder.cpp`), reached by the bridge's
  `scenario_start` and by `content::start_world`. That is a legitimate start
  input, but `scenario_start` builds it with its own code instead of calling
  `start_world`.
- **Host settings that are part of the state:** `start`, `stop`, `reset` and
  `skirmish_set_ai_enabled` (`enable_ai`).
- **Mods:** `ModManager::spawn_generated_unit` (`src/mod/mod_manifest.cpp`) creates
  a unit and writes its components directly. No game path calls it; tests do.
- **Not rules state:** `note_fuel_supply_reason` (HUD text),
  `record_external_action` and `match_record().set_info` (the match record).

**One rule is still decided in GDScript:** `_resolve_build_target` and
`_build_site_occupied` in `godot/project/main.gd` move a structure order to a
nearby valid spot within the click tolerance and refuse a spot that overlaps the
engineer's waiting builds. The simulation then validates what it is sent.

## The ECS and where state lives

- An entity is a `uint32_t` id (`sim/src/ecs/entity.hpp`); a match does not reuse
  ids. Components are plain structs in paged arrays with a 64-bit mask per entity
  (`sim/src/ecs/component_manager.hpp`). A query without a list walks ascending
  ids.
- **Much state is not in components.** `ProductionState`, `CombatState`,
  `AiState` and `OrderState` are plain structs of ordered tables. The logistics,
  territory, power, port, road, control-point, delivery, requisition, vision,
  pathfinding, spatial and terrain classes each own private tables. `Simulation`
  holds many more members of its own.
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

The same allowlist covers real floating point that is left: the old snapshot and
input-command codec (`sim/src/network/types.hpp`, `portable_snapshot.{hpp,cpp}`,
with `<cmath>` in `types.hpp`), to be removed when the bridge drives `mow_net`,
and `<cstdio>` in `sim/src/util/host_io.cpp` for log formatting. The check passes
with 451 allowlisted occurrences, most of them the kept roundings. The check reads
text, not types.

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
  `mow_runner --content-hash` prints it. `mow_net` compares it in its handshake.
  The game does not (nothing in it builds a `MatchIdentity`), and saves and
  replays do not record it.
- **Still hardcoded in code** (not data): cell and grid sizes and limits; search
  and placement patterns (landing, unloading, drop retries, airfield sampling,
  spawn offsets); airfield approach and taxi geometry, which affects timing;
  optional scenario and layout defaults; fallback transport speeds;
  `Simulation::create_unit`'s placeholder body and weapon; logistics registration
  helpers and territory scoring and installation bonuses that no match calls; and
  `Skirmish`'s airbase figures.

## Hashes, saves and replays

- `Simulation::full_state_hash()` is FNV-1a 64 of `write_full_state`. `state_hash()`
  is an older partial hash that the match record samples. One full hash took about
  9 ms in the Broken Strait measurement recorded in step S26 (MSVC Release).
- **Saves** (`sim/src/simulation/save_game.{hpp,cpp}`, files through
  `src/content/save_file.cpp`): magic `MOWS`, **version 29**, tick, length,
  checksum, state. Other versions are refused. Loading is all or nothing.
- **Replays** (`sim/src/simulation/replay_file.{hpp,cpp}`,
  `src/content/match_replay.cpp`): magic `MOWR`, **version 29**: setup, every order
  not from the AI, the final hash and a checkpoint every 100 ticks.
- **Not recorded:** the content (no hash in either file), the AI's orders, and
  anything done by a debug or direct call. A match where a person and the AI share
  a faction is not supported. There is no migration from older versions.
- **The game does not use these formats.** The bridge binds no save or load; the
  only replay it binds is `Skirmish`'s `G08R2`. `tools/mow_runner` is the user of
  `MOWS` and `MOWR`. The game writes a JSON match record
  (`sim/src/simulation/match_record.cpp`, format version 1).
  `src/replay/` is an older snapshot-based recorder.

## Determinism and safety checks

| Check | Where |
|---|---|
| Same seed and commands twice, hash after every tick | `tests/test_determinism.cpp` (in `rts_integration_tests`) |
| Save and load round trip, replay | `tests/test_full_state_roundtrip.cpp`, `test_save_game.cpp`, `test_replay_game.cpp`, CTest `runner_end_to_end` |
| Cross-platform golden | `tests/golden/scripted_match.hashes`; CTests `scripted_golden`, `scripted_golden_survives_save_and_load`, `scripted_golden_detects_a_change` |
| Reader mutation tests | `tests/reader_mutations.cpp`; CTest `reader_mutations` |
| Banned tokens | CTests `sim_purity`, `sim_purity_self_test`, `net_purity` |
| Trig tables unchanged | `sim_trig_tables_current` |
| `log_message` refuses `Fixed` and `Amount` | `sim_cannot_log_fixed`, `sim_cannot_log_amount` |
| Bridge methods classified | `bridge_methods_classified` and its self-test |
| Equal-budget faction balance | `faction_balance` |

**Two golden files.** `scripted_match.hashes` is the one that must match on every
compiler and system; step S27 records it as byte-identical from MSVC and GCC 13.
Clang, macOS and ARM have not been tried. The older
`tests/golden/legacy-msvc-windows.txt` (CTest `legacy_golden`) is **failing on
purpose**: later steps changed what its checksum reads and some results (S24b-3
2B, 2C, 5D and 5E in the plan), the checked-in file was deliberately left alone,
and it stays red until the user decides whether to re-record or retire it. So the
full CTest run is not green today. On 2026-11-28 an existing, up-to-date Windows
MSVC Release build passed 22 of its 23 CTests, `legacy_golden` being the one.

**Sanitizers.** `-DMOW_SANITIZE=ON` (`sim/cmake/mow_sanitizers.cmake`): ASan on
MSVC, ASan and UBSan on GCC and Clang, without the Godot bridge. S27 records MSVC
ASan and GCC ASan+UBSan clean; the GCC run passed the flags through a script, so
the CMake GCC and Clang path was not verified there.

**Mutation tests** damage saves, replays, commands, lockstep messages and the
older network and replay readers. They are random, so a hand-made save may still
reach a state the loader should refuse, and a save is not signed.

## Multiplayer

`net/` has a versioned, bounds-checked wire format, a `Transport` interface, an
in-memory `LoopbackLink` and `LockstepSession` (input delay, one batch per player
per tick, full-state hash checkpoints, a desync report naming the tick, a
handshake with build, setting, content hash and starting state).
`src/network/tcp_link.cpp` adapts the TCP code to `Transport`. Tests exercise it.

**Not wired into the game:**

- The bridge steps the simulation itself and never creates a `LockstepSession`.
  The only networking calls it binds are the visual-pack handshake pair, which go
  to the older `NetworkManager` (`src/network/network_exports.cpp`), and a query
  for whether a multiplayer session exists. `main.gd` calls
  `set_expected_visual_pack` at start-up, which creates that manager and attaches
  it to the running simulation as its `NetworkPort`; it only looks up
  `send_visual_pack_handshake`. No host or join call is bound.
- `NetworkPort`, `NetworkManager`, the portable snapshot and the old float
  command codec are still present.
- A view cannot build an `InputCommand` without issuing it, which lockstep's
  `submit` needs.
- Intelligence tracking has one observer, so two human players cannot each have
  their own.
- No NAT traversal.

## Where the code does not yet meet the rules

Most important first. The rules themselves are in `CLAUDE.md` and are unchanged.

1. **Commands are not the only way to change the simulation:** the public
   mutators, 15 debug bridge methods and `Skirmish`'s direct component write
   ([above](#ways-a-host-still-changes-the-world-other-than-by-command)).
2. **Rules outside the simulation:** `Skirmish`'s end rule and set-up in
   `src/content/skirmish.cpp`; structure-site snapping in
   `godot/project/main.gd`.
3. **Not ECS-shaped.** Managers and `Simulation` hold state and behaviour;
   `sim/src/simulation/simulation.cpp` is about 5,200 lines; systems are member
   functions, some with per-unit methods. The world and `view<>` design in
   section 3 of the plan was not built. Component type numbers are still assigned
   by first use (saves use a fixed list instead).
4. **Warnings and strict flags cover only a sliver.** `mow_sim` (five source
   files) has warnings as errors and strict floating point. `mow_sim_legacy`,
   which is nearly all the rules, has neither; only float equality is an error,
   and only on GCC and Clang (`sim/CMakeLists.txt`).
5. **Hot-path storage and allocation.** Much state is in `std::map` and
   `std::set`, not contiguous arrays, and queries such as `entities_with` return a
   new vector. `rules` code was not audited for per-tick allocation.
6. **Process-wide state in the simulation:** `runtime_simulation()`, the installed
   host and definition source, the cached catalogs and the component type counter.
   The catalogs are not in a save.
7. **Content hash:** peers in the game do not compare it; saves and replays do not
   carry it.
8. **Balance figures still in code** ([above](#data-and-content)).
9. **Single-precision behaviour is kept** (in whole numbers), and the old float
   snapshot and command codec are still inside `sim/`.
10. **Tests.** `legacy_golden` fails. `tests/economy/` and `tests/faction/` are
    **not built by any target and are stale**; they are kept, not maintained.
    That every system has its own tiny-world unit test was not audited.
11. **Debug tooling:** there is a headless runner and the HUD match clock; no
    state-hash overlay or command-log viewer was found in the game.
12. **View boundary:** older per-unit bridge queries remain beside the batched
    snapshot calls.

Other debts: DDD module names were not applied; `godot/project/rts.gdextension`
still lists `librts_simulation` as a Linux and macOS dependency although no such
library is built now; mod units get attack damage and range the wrong way round
(`src/mod/mod_manifest.cpp`, kept on purpose here); `update_harvesters` passes a
node id where `extract_resource` expects an extractor id.
