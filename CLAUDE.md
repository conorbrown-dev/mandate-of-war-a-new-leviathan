# CLAUDE.md

Read `AGENTS.md` first, then `docs/HANDOFF.md` and `docs/STATUS.md`.

## Worktrees

Do all work in a dedicated git worktree on its own task branch, never in the primary checkout, which holds the user's in-progress changes. Build and test inside the worktree, report its path and branch when finished, and remove only worktrees you created. See "Use Git Worktrees" in `AGENTS.md` for the full rules.

# Mandate of War: Agent Guide

Near-future RTS in C++ and Godot. The game rules run in a deterministic, engine-independent C++ simulation built as an ECS. Godot handles rendering, input, audio, and UI around it. Read this file fully before changing code.

## Commands
Migration status: steps S0 to S28 of `docs/architecture/migration-plan.md` have been worked through, but the code does not yet meet this file everywhere and some parts of the plan are not done (a lockstep match has no menu and the playable view plays one side only, no CI gate, among others). See "What is left" there and the gaps list in `docs/architecture/README.md`. Everything builds from the root CMake project; `sim/` is also a CMake project of its own.

- Build everything (works today, Windows MSVC or Linux g++): `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release` then `cmake --build build --config Release`. This fetches godot-cpp.
- Build and test the whole simulation alone (`mow_sim` plus the legacy rules code `mow_sim_legacy`), no Godot, network or downloads (works today): `cmake -S sim -B build-sim && cmake --build build-sim && ctest --test-dir build-sim --output-on-failure`.
- Run unit and integration tests (works today): `ctest --test-dir build --output-on-failure -C Release` (for a `tools/build_windows.ps1` build, `--test-dir build/windows`). 28 CTests, among them the programs `rts_tests`, `rts_integration_tests`, `reader_mutations` and `faction_balance`, the two-process network match `netplay_two_processes`, the golden tests and the checkers (`host_write_access`, `build_identity` among them). All are meant to pass on Windows MSVC; `legacy_golden` has a recording for MSVC only and shows as Skipped elsewhere. A zero-test run is a failure.
- Determinism, save/load round-trip and replay tests (work today): they are test cases inside `rts_integration_tests` (`tests/test_full_state_roundtrip.cpp`, `test_save_game.cpp`, `test_replay_game.cpp`, `test_component_state.cpp`, `test_simulation_state.cpp`), so the command above runs them. The same seed and commands twice, tick by tick, is `tests/test_determinism.cpp` there.
- Cross-platform golden (works today): `tests/golden/scripted_match.hashes` holds `full_state_hash()` through seeded, command-driven matches, one file for every compiler and system. CTests `scripted_golden`, `scripted_golden_survives_save_and_load` (every match saved and reloaded every 197 ticks) and `scripted_golden_detects_a_change`. Program `mow_scripted_golden`, run from the repository root: it compares; only `--record` writes, for an intended rule or data change, committed together with that change; `--print --scenario NAME --every 1` finds the tick two builds part. A second file, `tests/golden/skirmish_match.hashes` (program `mow_skirmish_golden`, same `--record`, `--file` and `--print` options; CTests `skirmish_golden` and `skirmish_golden_detects_a_change`), pins what those matches do not reach: the native skirmish (`src/content/skirmish.cpp`, with the checksum its replays use) and a battle on a bare `Simulation`. GitHub CI (`.github/workflows/ci.yml`) runs CTest on Ubuntu and Windows. The older MSVC-only `legacy_golden` (`rts_legacy_golden`) is separate.
- Reader mutation tests (works today): CTest `reader_mutations` (`tests/reader_mutations.cpp`): damaged saves, replays, commands and lockstep messages. `--explore N` tries other inputs, `--trace` names the input that crashed, `--only NAME` runs one test.
- Sanitizer builds (works today): configure a build folder of its own with `-DMOW_SANITIZE=ON` (root or `-S sim`): AddressSanitizer and UndefinedBehaviorSanitizer on GCC and Clang, AddressSanitizer alone on MSVC (verified there, in RelWithDebInfo; the GCC and Clang CMake path is not yet verified). It leaves out the Godot bridge and does not fetch godot-cpp. Run CTest with `--timeout 3600`; the integration and mutation tests each take about 25 minutes under MSVC's.
- Run a headless match (works today, no Godot): `build/tools/mow_runner --scenario broken_strait --ticks 600 [--seed N] [--commands orders.txt] [--hash-every 100]`, also `--save-at T --save-to FILE`, `--load FILE`, `--record FILE` and `--replay FILE` (exit 2 on a desync). The orders-file format is in the header of `tools/mow_runner.cpp`; `ctest -R runner_end_to_end` drives it.
- Build the GDExtension (works today): it is the `rts_gdextension` target of the same build; on Windows use `tools/build_windows.ps1`. It copies its DLL into `godot/project/bin/`.
- Run the game in Godot (works today, Windows): `tools/run_game.ps1`, or double-click `Play vs AI.cmd` to build and start a skirmish. Godot validation scenarios: `python tools/validate.py contracts` or `python tools/validate.py <scenario>` (see `docs/architecture/README.md`, "Godot scenarios"). The bridge's debug methods are off unless the run asks for them when it starts (`src/bridge/debug_mode.hpp`): the validation and developer scripts do by themselves; otherwise set `MANDATE_DEBUG_BRIDGE=1`.
- Banned-token check (works today): `python tools/check_sim_purity.py` (CTest `sim_purity`; `sim_purity_self_test` tests the checker; `net_purity` runs it with `--root net`; `sim_cannot_include_godot` is the separate compile test). It scans `sim/include` and `sim/src`, not `sim/tests`, for Godot names, floating point (types and literals), the kept single-precision helpers, clocks, standard random numbers, unordered containers, unmarked `std::sort`, banned headers and includes of outer-layer headers. It reads text, not types. Exceptions only in `sim/purity_allowlist.txt`, each with a count, a reason and either a removal step or "kept until the user decides"; counts may only go down.
- Try a network match (works today, this machine only): `build/tools/mow_netplay --host 51300` and `--join 51300` (its other options show each way a match stops; `ctest -R netplay` drives it), or two headless Godot runs of `godot/project/demo_network_peer.gd` (see its header).
- Bridge method check (works today, CTests `bridge_methods_classified` and its self-test): `python tools/check_bridge_methods.py`, against `gdextension/bridge_methods.txt`; it also fails if an order could go round a network match's lockstep session.

## Architecture in one paragraph
Everything that decides what happens in the game lives in mow_sim. Godot only (a) turns player input into commands and (b) draws what the simulation says is true. If a rule would come out differently depending on the machine, the frame rate, the compiler, or the graphics card, it is in the wrong place.

## Layers and dependency direction
- mow_sim: pure C++ (ECS world, components, systems, commands, tick, fixed-point math, RNG, hashing, serialization). Depends on the standard library only. In the build it is two targets in `sim/`: `mow_sim` (numbers, trigonometry, hashing) and `mow_sim_legacy` (the rules, in `sim/src/<module>/`).
- mow_content: loads data files into definition structs for mow_sim. It is the `rts_content` target (`src/content/`, with `src/content_id/`, `src/mod/`, `src/map/`, `src/stats/`).
- mow_bridge: the GDExtension layer, the only code that includes godot-cpp. Owns a sim instance, accepts commands, advances ticks, exposes snapshots. Everything that is not a Godot type lives in `src/bridge/` (`rts_bridge_core`: `Session`, `FrameClock`, `SnapshotHistory`, `NetMatch`), which tests and tools drive without the engine; `gdextension/gd_extension.cpp` only converts arguments. The simulation has no C functions: the bridge calls `rts::Simulation` and the module functions, so a changed type is a compile error, and the checks on the engine's signed numbers are in `src/bridge/arguments.hpp`. Orders that name a place go through `src/bridge/orders.hpp`, which refuses one that is no number (it must never become 0, the middle of the map). Outside the simulation, `src/edge/numbers.hpp` (`rts::edge`) is the way between `Fixed`/`Amount` and floating point; its `fixed_from`/`amount_from` forms refuse NaN, infinity and out-of-range input (its `clamped_*` forms do not refuse). A host builds a world through `WorldSetup` (closed once a tick has run) and changes a running match only by command; `Simulation`'s direct writes are private. Tests use `test_access(sim)` (`tests/support/`) and the bridge's DEBUG methods `debug_world(sim)` (`src/bridge/debug_access.hpp`); `tools/check_host_access.py` says who may name either, see `docs/architecture/README.md`.
- Godot project: scenes, UI, camera, effects, input-to-command translation. No game rules in GDScript.
- mow_net: transport for commands and state hashes only. It is `net/` (`mow::net`: wire format, the `Transport` interface, the in-memory `LoopbackLink`, `LockstepSession`); it depends on the simulation, never the reverse, and the `net_purity` CTest holds it to the banned-token list. The TCP adapter, `TcpLink`, is with the socket code in `src/network/`. The bridge drives a `LockstepSession` in a network match (`src/bridge/net_match.hpp`): every host order goes to it through the simulation's order sink.
- tools/tests: headless runner, replay runner, tests. None require Godot.

Dependencies point inward only. mow_sim never includes Godot headers, and the build is set up so it cannot. Reason: this is what lets us test and replay without the engine and what makes peer-to-peer lockstep multiplayer possible.

## ECS conventions
- Entity = an ID. Component = plain data, no logic. System = logic over every entity having certain components.
- Prefer many small components over few large ones.
- Systems run in one explicit order defined in `sim/src/simulation/schedule.cpp`; `Simulation::step()` walks it and `Simulation::run_system` holds the code for each id. That order is a gameplay rule; do not reorder without a test (`tests/test_schedule.cpp` pins it) and a note.
- Systems keep no hidden state. All state lives in components or world resources so it can be hashed, saved, and replayed.
- Do not add rich entity classes, repositories, or per-entity update methods inside the simulation.
- DDD gives us vocabulary and module boundaries (Economy, Combat, Pathfinding, FogOfWar, Production, AI). Use the names in docs/glossary.md and add new terms there.
- Any iteration whose order can change the outcome must use a stable order (entity ID ascending, or an explicitly specified sort with a total ordering).

## Commands (the only way to change the simulation)
- Every player action becomes a command: issuing player, what it does, and the tick it applies on. Commands are small, immutable, and serializable with a fixed byte order.
- Only the tick function applies commands. Godot code, GDScript, and networking never edit components directly.
- Invalid commands (wrong owner, insufficient resources, dead target) are rejected deterministically inside the simulation, never crash, and never differ between machines.
- To add an action: define the command, handle it in the proper system, add a test, then wire a Godot input to create it.

## Determinism rules (NON-NEGOTIABLE in mow_sim)
Why: in lockstep multiplayer, all machines run the same simulation and only exchange commands. One tiny difference snowballs into a desync.
- No float or double in game rules. Use `mow::sim::Fixed` for positions, speeds, distances and angles; `mow::sim::Amount` (whole millionths) for materials, fuel, supplies, costs, use rates, health and damage; and whole ticks for timers and progress. No <cmath>. Systems take no time delta: one call is one tick. (The rules moved to these types in step S24; the single-precision outcomes kept on purpose and the old floating-point snapshot code that remains are listed in `sim/purity_allowlist.txt`.)
- No rand() and no <random> (distributions differ between standard libraries). Use the project's own seeded RNG; its state is part of the saved state.
- No <chrono>, time(), or frame delta time. Time is measured in ticks.
- No iteration over unordered containers or pointer-keyed containers where order can affect results. Never use addresses for ordering, hashing, or identity.
- No plain std::sort when equal elements can occur; use a strict total order with an ID tie-breaker, or std::stable_sort.
- No signed integer overflow. Use unsigned or checked arithmetic where overflow is possible.
- Initialize all memory. Hash and serialize field by field, never raw struct bytes (padding is garbage).
- No threads or parallel loops over simulation state unless the result is provably order-independent.
- No file, network, or environment access inside the simulation.
- Godot code may use floats and engine time freely for display, but must never write back into the simulation.
- Do not use Godot physics, navigation, or RNG for gameplay rules. They are not deterministic across machines.

## Data-driven content
- Unit stats, costs, build times, tech trees, and balance numbers live in data files loaded by mow_content, never hardcoded in systems.
- Adding a unit should usually mean a data entry, plus a new component or system only for a genuinely new behavior.
- Peers compare a content hash on connect; changing content changes the hash.

## Godot integration rules
- The bridge runs ticks from a time accumulator: add real elapsed time each frame, run as many fixed ticks as have accumulated (with a cap), render with interpolation between the previous and current snapshot. This is `bridge::FrameClock` and `bridge::SnapshotHistory`; call `advance(real_seconds)` once a frame and `presentation_poses(ids)` for what to draw. The simulation has no frame-time entry point, only `Simulation::step()`.
- Do not make one node per unit carry rules. Draw large unit counts with MultiMesh or the RenderingServer fed from a snapshot buffer.
- Keep calls across the GDExtension boundary few and batched. Pass packed arrays of per-frame data, not many per-unit calls with Variant conversions.
- UI is a view of snapshot data plus a source of commands. Use signals for UI events, but a signal never changes game state directly.
- GDScript is for scene glue, UI, and effects only. If it decides an outcome, move it into mow_sim.
- Do not call get_node or other tree searches in per-frame code; cache references.

## Testing requirements
- Every system has unit tests that build a tiny world, run a few ticks, and assert on component data.
- Determinism test: same seed plus same commands twice gives identical state hashes every tick. Must always pass.
- Golden hash test: the checked-in hash file must match on every supported compiler and OS. If it changes intentionally (a rule change), update it in the same commit and explain why in the message.
- Replay test and save/load round-trip test must always pass.
- Sanitizer builds (address and undefined behavior) must be clean.
- A bug fix includes a regression test that fails before the fix.
- Never weaken or delete a determinism or architecture check to make a build pass. Fix the code.
- Run the full test suite before saying a task is done.

## Game dev guidelines
Time and loops
- The simulation runs on a fixed timestep of 20 ticks per second (50 ms). This is one constant (`mow::sim::kTicksPerSecond` in `sim/include/mow/sim/ticks.hpp`); changing it changes every golden hash. The renderer runs as fast as it can and interpolates.
- Never tie rules to frame rate. If the game falls behind, run more ticks per frame up to a cap rather than lengthening the tick.

Performance
- Profile before optimizing and record what you measured in the commit message.
- Avoid heap allocation inside per-tick and per-frame code. Reserve vector capacity up front, reuse buffers, use arenas or pooled allocators, and prefer arrays of plain structs over pointer-linked structures.
- Store component data contiguously and iterate it in bulk.
- Pathfinding and spatial queries are the usual RTS hotspots. Use spatial partitioning (grid or similar) rather than comparing every unit with every other unit, and spread expensive work across ticks when possible.

Structure and scope
- Input produces commands and nothing else.
- Build vertical slices (select a unit, order a move, see it move, replay it) before broadening features.
- Prefer small systems that do one thing and can be tested alone.
- Add debug tooling early: tick counter, state hash overlay, command log viewer, headless match runner.

Saves, replays, and networking
- The full simulation state must be serializable and hashable at any tick. Any new state is added to serialization and hashing in the same change.
- Never put non-deterministic data (timestamps, machine IDs, display settings) in the simulation or in commands.
- Version the save and replay formats. Changing them requires a version bump and a migration or explicit rejection of old files.
- Netcode exchanges commands (with input delay to hide latency) and periodic state hashes; a hash mismatch is reported as a desync with the tick number.

C++ quality
- Use fixed-width integer types in the simulation. Treat warnings as errors on mow_sim.
- Prefer value types, std::array/std::span, and plain structs; avoid virtual calls and RTTI in hot paths.
- No raw owning pointers. Use RAII.
- Keep mow_sim's public headers small and documented; the bridge, content, net, and tools depend on them.
- Logging goes through the project's logger, never in hot loops. Use assertions in development builds; in release builds degrade deterministically.

Assets and repo hygiene
- Keep large binaries out of code directories and follow the existing asset pipeline (`docs/BUILDING_ASSETS.md`, `docs/AUDIO_SOURCES.md`, the generators under `tools/`, and the in-game credits in `godot/project/credits.json`). Git LFS is used only for the Godot Linux binary (`.gitattributes`); do not commit other large binaries without asking.
- Placeholder art is fine; do not block gameplay work on final assets.

## Workflow rules for agents
- The code does not yet match this file. `docs/architecture/README.md` lists where it breaks the rules today, `docs/architecture/audit.md` gives the starting findings and the status of each, and `docs/architecture/migration-plan.md` says what each step did and what is left. Legacy code (mostly in `sim/src/`, also in `src/`) is not a model to copy: new code follows these rules, and legacy code moves only through the planned steps. Do not move gameplay code, change the build layout, or convert arithmetic outside an approved step.
- Before editing, state which layer the change belongs to. If it changes what happens in the game, it belongs in mow_sim.
- Make small commits, one concern each.
- If a request would break a rule in this file, stop and explain the conflict instead of working around it.
- Update this file and docs/glossary.md when architecture or vocabulary changes.

## Definition of done

- The build and all tests pass, including determinism, golden hash, replay, round-trip, and sanitizer builds.
- mow_sim compiles with no Godot include path and passes the banned-token check.
- The game still runs in Godot and behaves as before (or documented, approved differences).
- CLAUDE.md, `docs/architecture/README.md`, `docs/architecture/audit.md`, `docs/architecture/migration-plan.md`, and `docs/glossary.md` all exist and match the code.
- Finish with a short summary: what moved, what changed in behavior, and what remains.

## Sourced models and assets

All sourced models must be royalty free for commercial use, and each one must be given credit in the game.
