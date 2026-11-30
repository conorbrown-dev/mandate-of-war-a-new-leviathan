# Architecture audit (Phase 0)

Written 2026-11-25 against `main` at `c059436`. Read-only: nothing was moved or
changed to produce this. Sections 1 to 6 are kept as written then: their paths,
line numbers and counts are those of that commit (the rules code has since moved
from `src/` to `sim/src/`). Section 7 gives each finding's status today.
Everything below was found by reading the repository,
not assumed. Where a number is a count of grep matches it says so, because a
match is not always a violation.

## 1. What the project is built from

| Item | Finding |
|---|---|
| Engine | Godot 4.7.2 (`config/features` 4.7, `compatibility_minimum = 4.7`), GL Compatibility renderer. |
| C++ integration | **GDExtension with godot-cpp**, not an engine module. godot-cpp is fetched by CMake at pinned commit `9c8aeff0…`, API 4.7. Descriptor: `godot/project/rts.gdextension`. |
| Build system | **CMake only** (>= 3.20, tested with 4.4.4). No SCons. `FetchContent` for godot-cpp and glm. C++20, extensions off. |
| Compilers and platforms | Windows x86_64 with MSVC is the primary platform (`/utf-8 /bigobj`). CI (`.github/workflows/ci.yml`) builds Release with g++ on Ubuntu 24.04 using Ninja. macOS arm64 is listed in `AGENTS.md` as headless-validated and is not in CI. No clang job. No project-wide warning flags, no `-Werror`, no floating-point flags, no sanitizers. |
| Third-party code | godot-cpp, glm 1.0.1 (used only by the dummy CPU renderer in `src/render/`), `ws2_32` on Windows. Everything else is in-repo: a JSON parser (`src/data/json_parser`), SHA-256 (`src/util/sha256.hpp`), a hand-written ECS, sockets. |
| Tests | A home-made `TEST(...)` framework (`tests/test_framework.hpp`). CTest runs four programs: `rts_tests`, `test_portable_snapshot`, `rts_integration_tests` (about 389 tests per `docs/STATUS.md`) and `faction_balance`. GDScript scenarios run through `tools/validate.py`. Tests pass a regex on `Results: N passed, 0 failed`. |
| Size | C++ in `src/`: 23.5k lines (`simulation.cpp` alone is 5,652). Bridge (`gdextension/`): 2.4k. Tests: 12k. Benchmarks: 2.2k. GDScript: 143 files, 25k lines (`main.gd` is 5,646). |

Not found: `docs/ARCHITECTURE.md`, `docs/EXECUTION_LEDGER.md` and the other files
`AGENTS.md` names as historical. `docs/adr/` holds one ADR (radio callouts).

## 2. How the code is laid out today

There is **one** native library, `rts_simulation`, built from 44 source files.
It is not a pure simulation. It also contains the TCP/UDP network stack
(`src/network/`), the replay file writer and reader (`src/replay/`), a dummy CPU
renderer that depends on glm (`src/render/`), filesystem and environment
access, and scenario loading (`src/simulation/skirmish.cpp`). `Simulation`, the
central class, owns a `Renderer`, a `NetworkManager` and a `ReplayWriter` as
members (`simulation.hpp` includes all three headers).

The bridge is `gdextension/gd_extension.cpp` (2,293 lines, one class,
`RtsExtension`, with 121 bound methods). It is the only file that includes
godot-cpp. `src/gdextension/` is stale: it is not in the CMake source list.

The ECS is real but small and unlike the target. `EntityManager` hands out
`uint32_t` IDs with a recycled free list. `ComponentManager` stores each
component type in `std::unordered_map<EntityId, T>` behind a virtual
`StorageBase`, with a bitmask map `unordered_map<EntityId, mask>` for queries.
Components are plain structs (good). Systems are not systems: the logic lives in
member functions of `Simulation` and in the `*Manager` classes (`CombatManager`,
`LogisticsManager`, `ProductionManager`, `AIManager`, and so on), most of which
keep their own `unordered_map<EntityId, …>` state outside the component store.
That state is invisible to any component-based hash or save.

### Where the rules live

- **Game rules**: C++, in `src/simulation/simulation.cpp` and the `*Manager`
  classes. The phase order is hard-coded in `Simulation::update`:
  receive packets, feed playback, apply network commands, apply local commands,
  then prediction, combat, environment, logistics and economy phases, then the
  AI, then the match record. That order is already a single place, which is
  useful, but it is code inside one function rather than a declared schedule.
- **Tick**: 50 ms, 20 ticks per second. The accumulator that turns frame time
  into ticks lives inside `Simulation::update(float delta_ms)`, with a float
  game-speed multiplier, and the simulation reads the wall clock for timing.
- **Rendering, input, UI, audio**: GDScript. `main.gd` calls
  `extension.call("update_simulation", delta * 1000.0)` from `_process`. Units
  are drawn with MultiMesh (good, matches the target).
- **Networking**: `src/network/`. It is already a command-based design:
  `InputCommand` (tick, entity, player, type, int16 x and y, extra) is the unit
  of exchange, commands are scheduled on a future tick, and peers compare a
  SHA-256 of a portable snapshot (`desync_count`, `last_desync_tick`). The
  handshake compares a map hash and a visual-pack hash. There is no content
  hash.
- **Commands**: the pipeline exists. `Simulation::issue_commands` encodes
  positions (scaled to int16), stamps the next tick, and `submit_commands`
  queues them; `process_command_internal` applies them. The AI uses it too
  (`issue_commands`, `issue_build_commands`, `issue_attack_commands`).
  But the bridge also exposes many direct mutators that skip it (see below).
- **Unit and balance data**: `data/unit_faction_stats.json` (about 25 unit entries, with hit points, speed, cost, build time, steering and weapon),
  `data/research_projects.json`, `data/ai_doctrines.json`,
  `data/balance_matchups.json`, `data/road_network.json`, `data/off_road.json`.
  Loaded by `src/ecs/components/factions.cpp` and friends, **from the filesystem
  inside the simulation library**, found through `content_data_path` and an
  environment variable. This is a good start: unit stats are data. Many other
  balance numbers are still constants in code (see violations).
- **GDScript versus C++**: 25k lines of GDScript. Most is presentation, UI and
  tests. A handful of rules and rule-feeding steps live in GDScript (listed
  below). Godot physics, navigation and `_physics_process` are **not** used
  anywhere (no matches).

## 3. What is already right

These are worth preserving; they make the migration cheaper than it looks.

- No file in `src/` outside the bridge includes a Godot header. The only
  `godot` text in the simulation is two comments.
- No Godot math types in the simulation (it has its own `Position`, `Velocity`).
- No `rand()`, no `<random>`, no `std::random_device` anywhere in the
  simulation. The code has no RNG of its own today, so there is no state to
  carry in snapshots yet. The AI and combat appear fully deterministic by
  construction.
- No threads, `std::async`, atomics or OpenMP.
- No pointer-keyed containers. No use of addresses for identity.
- The tick is already fixed (50 ms) and already independent of frame rate.
- A command pipeline, a replay format, a checksum exchange and a portable
  snapshot already exist, and `test_skirmish` and
  `network_loopback_batch_drives_identical_local_match_tick` already assert that
  two runs of one scenario produce identical per-tick checksums. We are not
  starting from zero on determinism; we are making an existing, partial
  guarantee complete and enforced.
- `Skirmish` already runs a whole match with no Godot, so a headless runner is
  largely a thin wrapper.

## 4. Violations of the target rules

"Count" columns are grep matches over the simulation sources (excluding
`gdextension/`, `src/gdextension/`, `src/render/`, `src/network/` and
`src/replay/` unless stated).

| # | Rule broken | Where | Why it matters |
|---|---|---|---|
| 1 | Sim owns I/O and presentation | `src/simulation/simulation.hpp` includes `network/network_manager.hpp`, `replay/replay_writer.hpp`, `render/renderer.hpp`; `Simulation` has `Renderer`, `NetworkManager`, `ReplayWriter` members | The core cannot be built or tested without sockets, files and a renderer, so `mow_sim` cannot be "standard library only". |
| 2 | Network and filesystem in the sim library | `CMakeLists.txt` links `ws2_32` into `rts_simulation`; `src/network/tcp_transport.cpp`, `discovery.cpp`, `socket_compat.hpp` | Same. Also puts a clock and sockets inside the determinism boundary. |
| 3 | Clock in rule code | `src/simulation/simulation.cpp:174,189` (`std::chrono::steady_clock` per tick); `src/network/discovery.cpp:71,215`; `src/render/renderer.cpp:77,110` | Only the tick-timing diagnostic feeds `last_tick_ms_`; it does not alter state, but it is a banned include inside the simulation, and it must leave before the banned-token check can pass. |
| 4 | Time is wall-clock milliseconds, not ticks | `Simulation::update(float delta_ms)`, `elapsed_ms_`, `game_speed_`, `tick_fraction()` in `simulation.hpp`/`.cpp:141-190` | The accumulator and the float speed scale belong in the bridge. The sim should expose `step(commands)` only. Phases take `50.0f` as a float "delta" and timers throughout are float milliseconds. |
| 5 | `float`/`double` everywhere in rules | 1,925 lines mention `float` or `double`. Heaviest: `simulation.cpp` (569), `simulation.hpp` (148), `ai_manager.cpp` (96), `logistics.cpp` (67), `production_manager.cpp` (60), `territorial_control.cpp` (56), `pathfinding.cpp` (51), `factions.hpp` (43, includes `Position`, `Health`, `Weapon`) | Positions, speeds, damage, costs, fuel and timers are all floats. This is the single largest piece of migration work. |
| 6 | libm calls whose results differ between machines | `<cmath>` in 25 files; `hypot` 57, `ceil` 28, `floor` 24, `sqrt` 17, `cos` 17, `sin` 16, `atan2` 5, `pow`, `fmod`, `atan` | `sin`, `cos`, `atan2`, `pow`, `hypot` are not required to be bit-identical across MSVC CRT, glibc and Apple libm. `sqrt` is exact under IEEE but still float. |
| 7 | Iteration over unordered containers | 21 files use `unordered_map`/`unordered_set` (about 88 occurrences). The ECS itself: `ComponentManager::entities_with<...>()` (no argument) iterates `unordered_map masks_`, 13 call sites use the no-argument form. Also `ProductionManager` (storages, lines, nodes, extractors, transports), `AIManager` (scout/sweep tasks, home guard, committed sets), `CombatManager::pending_fire_` and `explicit_attack_targets_`, `Simulation::move_targets_`, `queued_moves_`, `patrol_orders_`, `air_orbits_`, `SpatialGrid`, `Pathfinding::flow_field_cache_` | Iteration order of `std::unordered_map` differs between MSVC, libstdc++ and libc++. Wherever a loop's result depends on order (first to claim a node, who fires first, which target wins a tie) two machines can diverge. Each site needs checking; the sites that are only counted or looked up by key are harmless. |
| 8 | Sort with possible equal elements and no tie-breaker | `simulation.cpp:5034` sorts airfield exit candidates by `distance` only; symmetric positions give ties. (`ai_manager.cpp:591,654`, `logistics.cpp:429`, `simulation.cpp:254,1510,3898` already break ties or sort unique IDs. `stats_manager.cpp:160` sorts by timestamp but is match history, not simulation.) | `std::sort` is unstable and its tie order differs between standard libraries. |
| 9 | File, environment and process-directory access inside the sim | `skirmish.cpp` (reads scenario JSON, walks parent directories from the current directory to find the repo), `factions.cpp`, `map_loader.cpp`, `mod_manifest.cpp`, `off_road.cpp`, `road_network.cpp`, `util/environment.cpp` (`getenv`); `<filesystem>` in 6 files, `<fstream>` in 11, `<iostream>` in 9 | Loading belongs in `mow_content`; the sim should receive plain definition structs. Console output in sim code also needs to go through a logger. |
| 10 | State outside components, so it cannot be hashed or saved uniformly | Per-manager maps listed in row 7; `ProductionManager::storages()` holds each faction's resources; `Simulation` members such as `ferry_flights_`, `patrol_orders_`, `queued_moves_` | The target requires all state in components or world resources. Today there is no single "state" to hash, save, or replay. |
| 11 | Hashing is partial and platform-dependent | `Skirmish::checksum()` (`skirmish.cpp:192`): FNV-1a over `std::bit_cast<uint32_t>(float)` of positions, velocities, health, a few resource fields and the production queue. `NetworkManager` hashes a SHA-256 of the portable snapshot (positions, velocities, health, dead flag) | Misses orders, AI state, territory, fuel, research, cooldowns, so a divergence there goes unseen until it reaches a hashed field. Hashing float bit patterns makes the hash only as portable as the float math. |
| 12 | Snapshot format is float-based and capped | `network/portable_snapshot.*`: float x,y,z; `static_assert` on IEEE-754; 100,000-entity cap | Fine as a presentation or debug snapshot; wrong as a state save or lockstep hash. |
| 13 | Direct mutation from the bridge bypasses commands | In `gdextension/gd_extension.cpp` and called from `main.gd`: `create_unit_with_type` (main.gd:610, 615, 1956, 3029), `create_unit` (1915), `economy_add_resource_node` and `economy_assign_fuel_depot` (2017-2019), `add_public_road` (2621), `queue_road` (5024), `queue_faction_structure` (5146), `queue_faction_unit` (830), `destroy_resource_site` (2932, 2945), `set_game_speed` (3470) | A peer that does these locally will diverge from the other peers, and a replay will not contain them. Scenario set-up is a legitimate "tick 0" input but must be expressed as commands or as content, not as live calls. Several (`queue_*`, `destroy_resource_site`) are in-match actions and must become real commands. |
| 14 | Game rules in GDScript | `main.gd:4590-4610` `_process_pending_build_order`: the engineer must be within 4 m of the site (`dx*dx+dz*dz > 16`) before the structure is queued in the sim. That is a rule and it lives in the view, so different clients would act differently. Also the build queue (`queued_build_orders`) and the "advance to next order" step in `main.gd:4620-4640` | Moves the decision of when an order takes effect out of the sim. Becomes a "move then build" order inside `mow_sim`. |
| 15 | World generation in GDScript with Godot's RNG feeds the rules | `main.gd:2596-2625` builds the public road network (`RandomNumberGenerator`, seed `7700 + map_size_km`) and calls `add_public_road`; `main.gd:2658-2684` places generated settlements (seed `91000 + map_size_km`) | Godot's seeded generator is stable in practice, but this is a Godot facility deciding gameplay-relevant layout (roads change movement), and each peer would generate it independently from floats. Cosmetic uses (vegetation at 2766, 3908, 4007) are fine and stay in Godot. |
| 16 | Balance numbers in code | *(Paths as on 2026-11-25; these files have moved under `sim/src/`: see section 7, row 16.)* Named constants: FOB costs (`simulation.cpp:1419-1420`: 500 metal, 250 energy), FOB build time (`territorial_control.cpp:522`: 10,000 ms), installation radius (`territorial_control.cpp:148`), claim radius 8 and extractor tolerance 5 (`production_manager.cpp:244-323`), runway operation time and safe-return reserve (`logistics.hpp:186-189`), default flight altitude 1,500 m (`factions.hpp:62`), default weapon ceiling 15,000 m (`weapon.hpp:9`), movement tuning (`movement_tuning.hpp`), AI thresholds in `ai_manager.cpp`. 38 named constants were found; inline numeric literals were not counted. In GDScript: `SKIRMISH_PRESENTATION_STARTING_MATERIALS := 5000.0` (`main.gd:5`) and the starting-fuel counterpart | The target keeps balance in data files. The unit table is already data; these are not. |
| 17 | Command position encoding is limited and uses floats | `network/types.hpp:67-86`, `Simulation::issue_commands`: `round(value * scale)` into `int16_t`, scaled back with a float divide. Range at the default scale of 100 is plus or minus 327 m, with `command_position_scale_` adjustable per world | Round-trip through float is the only float in the command path. Commands should carry fixed-point or integer cell coordinates. Whether the current scale covers the 26 km maps was not verified. |
| 18 | God object | `Simulation`: 767-line header, 5,652-line source, well over a hundred public members that mix commands, queries, scenario set-up, rendering, replay, networking | Not a rule violation by itself but it is what blocks the strangler migration; each rule slice must be cut out of it. |
| 19 | Dead or misplaced code | `src/gdextension/` (not built), `src/render/` (dummy renderer; `AGENTS.md` says it is not real rendering), `test_dl.cpp`, `test_dl2.cpp` at the repository root | Remove or relocate before the layers are enforced. |
| 20 | Component type IDs depend on registration order | `ComponentMask` is a fixed-width integer with one bit per component type, assigned by registration order via `component_type<T>()` | Adding components past the mask width silently breaks; type IDs depend on first-use order, which differs if registration order differs. Fine for a replacement, since it will be explicit. |

## 5. What could not be established without running things

- Whether the current tests pass on this machine. No build directory exists in
  the new worktree and nothing was built for this read-only phase. The
  migration plan starts by building and recording a baseline.
- Whether any current cross-compiler difference already exists (MSVC versus
  g++). No golden hash is checked in today.
- Which of the roughly 88 unordered-container uses are iterated in a way that
  affects results. The audit lists the dangerous ones (row 7) from reading the
  headers; the plan includes a pass that proves each remaining one safe or
  replaces it.
- Whether win/lose evaluation is native only. It appears so (`Skirmish::result`,
  `ControlPointBattle`), with GDScript only displaying it.

## 6. Uncommitted work in the primary checkout

The primary checkout holds unfinished infantry-formation work (issue #34):
edits to `src/ai/ai_manager.cpp`, `src/combat/combat_manager.cpp`,
`src/ecs/components/factions.{hpp,cpp}`, `CMakeLists.txt`, unit data, a new
`tests/test_infantry.cpp`, and a good deal of GDScript. The audit above was done
on committed `main`, so it does not include that work. Those are exactly the
files the migration will touch first, so they should be committed or merged
before any code moves. Raised again in the migration plan.

## 7. Status of each finding (2026-11-30, after step R5)

Checked against the code on branch `arch-ecs-restructure`. "Resolved" means the
finding no longer holds; step names are rows of `migration-plan.md`. The fuller
list of what still breaks the rules is in `README.md`.

| # | Status | What is true today |
|---|---|---|
| 1 | Resolved (S4 to S6, R4) | The renderer is gone, `Simulation` has no `NetworkManager` or replay writer, and R4 removed the `NetworkPort` pointer and the old snapshot type with the old networking stack. |
| 2 | Resolved (S5) | Sockets and `ws2_32` are in `rts_network` (`src/network/`). |
| 3 | Resolved (S6, S14a) | No clock under `sim/`. Tick timing is in `src/bridge/frame_clock.cpp`; clocks remain in `src/network/`. |
| 4 | Partly (S14a, S23b) | `Simulation::step()` is one tick and timers are ticks. The accumulator is `bridge::FrameClock`. `Skirmish::update(float)` in `src/content/skirmish.cpp` is a second float accumulator. |
| 5 | Resolved for the rules (S15 to S24, R4) | Rules use `Fixed`, `Amount` and ticks. The kept single-precision outcomes are reproduced in whole numbers (`sim/purity_allowlist.txt`). The old snapshot and float command codec went in R4. |
| 6 | Resolved (S15 to S24, R4) | Nothing under `sim/` includes `<cmath>`. |
| 7 | Resolved (S8, S9, S25a) | No unordered container under `sim/`; the purity check refuses new ones. |
| 8 | Resolved (S11, S24) | Every `std::sort` under `sim/src/` carries a `total-order` note (the check verifies the note, not the claim). The airfield exit candidates use `std::stable_sort`. |
| 9 | Resolved (S7, S25a) | Data is read by `src/content/` and handed over through `DefinitionSource`. `sim/src/util/host_io.hpp` still declares file calls (the rules use it for logging only), and `host_io.cpp` uses `<cstdio>` to format messages. |
| 10 | Resolved (S9, S13, R3b, R3c) | All deciding state is in one `MatchWorld` with a tested resource list, as components and resources, and is written, read and hashed by `write_full_state`. Some rules are still methods of resource classes (`README.md`). |
| 11 | Resolved for the new paths (S9 to S13, S27, R4) | `full_state_hash()` covers the whole state. The partial `state_hash()` (the match record samples it) and `Skirmish::checksum()` still exist. |
| 12 | Resolved (R4) | The float portable snapshot was removed with the old networking stack. `src/replay/` keeps an older container that only tests use. |
| 13 | Resolved for the game (S12a to S12j, R1) | `BYPASS` is 0. The 14 `DEBUG` bridge methods do nothing unless the run asked for them at start-up. World set-up goes through `WorldSetup`, which refuses once a tick has run. `Simulation`'s mutators are still public C++, used by the tests. |
| 14 | Resolved (S12e, S12f, R1) | The engineer's approach rule, build queue, structure-site snapping and the waiting-build overlap check are in the simulation (`Simulation::resolve_structure_site`). |
| 15 | Resolved (S12g to S12i) | Roads, villages and buildings come from `sim/src/simulation/world_layout.cpp` with `Pcg32`. Godot's generator remains for vegetation. |
| 16 | Partly (S25b) | Most figures are in `data/balance.json`, declared in `sim/src/data/balance_rules.hpp`; the unused GDScript starting-resource constants are gone. Still in code: search and placement patterns, airfield approach and taxi geometry, `create_unit`'s placeholder body and weapon, unused logistics registration figures and zone progress rates (R5 removed the zone progression no code called), fallbacks for incomplete rosters, and `Skirmish`'s airbase figures (see the S25b row and `README.md`). The files this row names are now `sim/src/simulation/simulation.cpp`, `sim/src/ecs/components/territorial_control.cpp`, `sim/src/production/production_manager.cpp`, `sim/src/logistics/logistics.hpp`, `sim/src/ecs/components/factions.hpp`, `sim/src/ecs/components/weapon.hpp`, `sim/src/simulation/movement_tuning.hpp` and `sim/src/ai/ai_manager.cpp`; the old line numbers no longer apply. R6 moved the remaining figures a match or a staged world uses (`create_unit`'s body and gun, recovery radii, fallback speeds, installation bonuses, zone rates, the native skirmish's airfield) into `balance.json`; what stays in code is listed in `README.md`, "Data and content". |
| 17 | Partly (S24b-3 5C) | The command still carries two `int16` positions at 100 steps a metre (theatres of 327 m or less) or 1 (larger), so orders on larger maps are rounded to a metre. No floating point is used (`encode_command_steps` keeps the old rounding in whole numbers). The planned codec with raw `Fixed` values was not built. |
| 18 | Resolved (R3a to R3c) | `Simulation` is a facade split by job into `simulation*.cpp` and the command files; the systems are in module folders. `simulation.hpp` is still large (about 740 lines). |
| 19 | Resolved (S4) | `src/gdextension/`, `src/render/` and `test_dl*.cpp` are deleted. Other stale material remains: `tests/economy/` and `tests/faction/` are built by nothing. |
| 20 | Resolved (S13a, R3b) | Component type numbers come from one fixed list (`sim/src/ecs/component_types.hpp`), at most 64. Saves and hashes write their own fixed order (`component_state.cpp`). |

**Entity ids (the user's decision, 2026-11-30).** Section 2 describes ids
recycled from a free list. Today a match does not reuse them (`README.md`, "The
ECS and where state lives"). The plan's index-and-generation ids with lowest-free
reuse were not built; the user decided to keep the current ids, and this is
recorded as an accepted difference from the plan.

Since section 5 was written the build and tests have been run, and MSVC and GCC
have been compared: both reproduce `tests/golden/scripted_match.hashes` (S27
row). The infantry work of section 6 was merged before step S4.
