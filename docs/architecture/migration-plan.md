# Migration plan: "ECS in the middle, clean edges around it"

Status: **approved with the recommended defaults (2026-11-25). Stage A (S0 to S3) is done. Stage B: S4 to S10 are done (S9 in seven slices, S9a to S9g, including the approved canonical-fire-order change); S11, the physical move into `sim/`, remains.**
The infantry work (#34) was committed on `main` as `2a20c20` and merged into this branch before S4. Gameplay is unchanged so far: the legacy golden matches exactly after every step.

| Step | State | Evidence |
|---|---|---|
| S0 baseline | done | MSVC 19.44 Release, 4 of 4 CTest programs passed before any change. `tools/build_windows.ps1` fails on this machine (it looks for `vswhere.exe`, which is not installed); builds used `vcvars64.bat` from VS 2022 Build Tools directly. |
| S1 legacy golden | done | `tests/golden/legacy-msvc-windows.txt`, CTest `legacy_golden`. Only the MSVC recording exists; other platforms report Skipped until recorded. |
| S2 `mow_sim` skeleton | done | 24 tests (108k checks), negative Godot-include test, purity check and its self-test, all passing; builds standalone. |
| S3 CMake hygiene | done | Global `include_directories` removed; compile commands unchanged. |
| S4 dead code | done | `src/render` (dummy renderer, the only glm user), unbuilt `src/gdextension`, `test_dl*.cpp` and Linux-only `rts_benchmark` deleted; glm is no longer fetched. |
| S5 network out | done | `Simulation` talks to an abstract `NetworkPort`; `NetworkManager` lives in the new `rts_network` library. `Simulation::step()` runs one tick. **Deviations:** the frame-time accumulator stayed inside `Simulation::update` until S14a (now `FrameClock`), and `step()` takes no command list until S12. |
| S6 replay and clock out | done | `ReplayRecorder` (new `rts_replay`) watches through `Simulation::set_tick_observer`; `step()` reads no clock (timing is in the legacy `update` driver). |
| S7 file/env/console out | done | Rules code reaches the world only through `HostIo` (`src/util/host_io.hpp`); new `rts_content` library holds the file-backed host, `Skirmish`, maps, mods, content ids and match history. **Deviation:** JSON for units, research, roads, off-road and heightfields is still parsed inside the simulation library from host-supplied text; definition structs from `mow_content` replace that in S25. |
| S8 paged component storage | done | `ComponentManager` keeps its API; storage is paged arrays plus a per-entity bit mask; `entities_with<>()` without a list is ascending-id. Legacy golden still exact, benchmark final hashes identical, 5,000-unit tick 1.60 to 1.28 ms (docs/PERFORMANCE.md). **Scope note:** entity-id allocation (free list) is unchanged and moves with S9. |
| S9a production state | done | `ProductionState` (`src/production/production_state.hpp`) is a plain struct holding every table, counter and pending job; `ProductionManager` keeps no state of its own. Its maps are ordered `std::map` (ascending id) instead of `unordered_map`; legacy golden still exact, so no old result depended on hash order. Serializer, reader (rejects short and hostile buffers) and hash are field by field; tests cover round trip, truncation, insertion-order independence and a mutation check on every field. New `Simulation::write_full_state()` / `full_state_hash()` start with production; the legacy `state_hash()` is untouched so the golden is stable, and S13 replaces it. `rts_simulation` now links `mow_sim`. Remaining S9 sub-steps: combat, AI, movement orders, spatial grid, pathfinding caches, entity-id allocation. |
| S9b combat state | done | `CombatState` (pending shots, explicit attack orders, damaged list; ordered `std::map`/`std::set`) and `ProjectileState` (shells in flight, capacity, spawn counter) are plain structs; `CombatManager` and `ProjectileManager` keep no state of their own. The per-pass target index stays a derived buffer, rebuilt every fire pass and outside the hash. Both are in `Simulation::write_full_state()`. Legacy golden still exact; 6 new tests (round trips, truncated and hostile buffers, ordering, per-field mutation check, full-hash coverage). Nothing iterated the old unordered containers, so no ordering risk here. Remaining S9: AI, movement orders, spatial grid, pathfinding caches, entity-id allocation. |
| S9c AI state | done | `AiState` (`src/ai/ai_state.hpp`) holds everything one AI player remembers: what it sees, search sectors and scout tasks, order counters and timers, wave plan, doctrine and difficulty, home guard, port squad, first-seen times. `AIManager` keeps only a pointer to the simulation. Sets and maps are ordered by id, so the one loop that iterated an unordered set (issuing moves to the port squad) now runs in ascending id; legacy golden still exact. 5 new tests including a per-field change check over 55 mutations. Remaining S9: movement orders, spatial grid, pathfinding caches, entity-id allocation. |
| S9d movement orders and flights | done | `OrderState` (`src/simulation/order_state.hpp`) holds move targets, queued waypoints, patrol orders, recon flight plans, ferry flights (with their `AirfieldApproach` curves, which gained `write`/`read`) and air orbits, all ordered by id. `Simulation` drives it and keeps none privately. Four of the six tables were unordered maps that were only looked up, never iterated, so no ordering risk; legacy golden still exact. 6 new tests, including that a restored approach flies on in lockstep with the original for 400 steps. Remaining S9: the rest of `Simulation`'s own members (match state, vision, logistics tables, ports, power), spatial grid, pathfinding caches, entity-id allocation. |
| S9e Simulation's own state, entity allocator | done | `Simulation::write_full_state()` moved to `src/simulation/simulation_state.cpp` and now writes the clock and switches, the entity allocator (`EntityManager::write/read`: live-id order, free list, next id), unit counts and cap, command log, playback and queued commands, match and key-site victory state, site claims, fuel and site captures, shipments, power tasks, transport rule, landing zones, routes, inbound forces and loss counters. The same file lists what is deliberately left out (presentation events and HUD text, the match record, per-tick derived caches) so "not state" is distinguishable from "forgotten". Shared byte helpers in `src/util/state_io.hpp`. Legacy golden exact. 5 new tests (allocator round trip, hostile buffers, recycling order is state, hash change per public setter, same commands give same hash every tick for 120 ticks). **Not yet covered, next:** terrain, roads, power grid, ports, logistics, territorial control, control-point battle, reinforcement delivery, requisition, vision memory, pathfinding grids, then component data (S13). |
| S9f sub-manager state | done | Every manager that owns tables gained `write()` (defined together in `src/simulation/manager_state.cpp`, with the list of what each leaves out): power grid, ports, control points, reinforcement delivery, requisition, roads, terrain, territorial control, logistics, the three pathfinding grids, the spatial index, the vision maps and the sighting logs. All are in `Simulation::write_full_state()`. Legacy golden still exact. 6 new tests: each manager's bytes change for each kind of mutation, caches that are pure memos do not change them, and unordered tables are written in id order. **Open decision, see Findings:** fire order depends on the standard library's hash order. Remaining before S9 is closed: nothing in S9 itself; component data and readers for saves are S13. |
| S9g canonical fire order | done (approved) | `SpatialGrid::query_all()` and `query_in_region()` return ascending entity ids, so fire order, projectile spawn order and nearest-enemy ties no longer depend on the standard library or on arrival history. **Behavior change, approved:** legacy golden re-recorded; `ai_match`, `logistics` and `scripted_assault` digests changed (new: `93325b7f…`, `df461290…`, `e92145cd…`), `bare_battle` unchanged, with the same final tick, entity count and result in every scenario. Sorting `query_in_region` as well changed nothing in the four scenarios, so it was made canonical for free of risk. Cost: combat benchmark (`rts_combat_benchmark 2000 100`) 6.7 to 7.2 ms average tick (+7%). The spatial index is now fully derived from positions, and its saved bytes list members in id order. New test fails without the fix. |
| S10 explicit schedule | done | `src/simulation/schedule.{hpp,cpp}` (standard library only) lists the 24 systems of one tick in order: bring in orders (advance tick, receive packets, playback, network commands, commands), then prediction, combat, the environment systems (roads, territory, control points, reinforcements, fuel supply, power grid, ports, recon flights, ferry flights, air discipline, match result, vision refresh), logistics, economy, then AI, match record and network update. `Simulation::step()` walks the schedule; `Simulation::run_system(SystemId)` is a switch with no default, so a system without code fails to compile. `environment_phase` was split into its parts in exactly its old order (checked textually while editing). `set_system_observer` gives tracing and profiling a hook. Legacy golden exact; 6 new tests pin the order and its dependencies. **Deviation:** Prediction, Combat, Logistics and Economy stay whole (large functions with shared locals); they split when their files move in S11. |
| S11 physical move into `sim/` | done | Seven `git mv` commits (foundation: ecs, spatial, data, host io, command types and codecs; then pathfinding, combat, logistics, production, AI, simulation), each building and passing all 11 CTest programs with the legacy golden exact. All 103 rules files now live in `sim/src/<module>/` and are built by the `sim/` project as `mow_sim_legacy` on top of `mow_sim`; `rts_simulation` is now an INTERFACE alias so every other target links unchanged. `cmake -S sim -B build-sim` builds and tests the entire rules code with no Godot, godot-cpp, glm or network anywhere in reach (6 of 6 tests pass), and the Godot contracts still pass except the known infantry-description gap. `tools/check_sim_purity.py` is enforcing: 149 ratchet entries allow 2,832 legacy occurrences (float 2,647, double 80, unordered_ 37, std::sort 27, `<cmath>` 22, `<unordered_map>` 11, std::chrono 3, `<unordered_set>` 2, `<cstdio>` 2, `<chrono>` 1), each naming the Stage D step that removes it; a new file or a higher count fails. `--suggest` prints entries for uncovered files. **Deviations:** (1) module folders keep today's names (`production`, `simulation`, ...) instead of the DDD renames in section 1; renaming costs include churn for no behavior and can follow in S28. (2) `mow_sim_legacy` does not get `/W4 /WX /fp:strict`: strict float flags would change float results and fail on legacy conversions, so it keeps the defaults it always had until S24 deletes the target. (3) On Linux and macOS `rts_simulation` was a shared library and is now static, linked into the extension; the copy of that shared library into `godot/project/bin` is gone. **Not verified here: only MSVC on Windows was built.** (4) Sim-only tests still live in `tests/`; they move when their module converts. (5) `src/network` is split: command types and the codecs are in `sim/src/network`, the transport stays in `src/network` until S26. |
| S12a bridge classification | done | `gdextension/bridge_methods.txt` classifies all 121 bound methods: 55 QUERY, 31 SETUP, 8 COMMAND, 7 DRIVER, 5 IO and **15 BYPASS**. `tools/check_bridge_methods.py` (CTests `bridge_methods_classified` and its self-test, no Godot needed) fails on an unclassified or stale method, an unknown class, or a BYPASS without an S12 slice in its note, and the BYPASS count is a ratchet (`#! bypass_max`). The 15 BYPASS methods: `queue_road`, `queue_faction_structure`, `queue_faction_unit`, `destroy_resource_site`, `reinforcement_delivery_select_zone`, `reinforcement_delivery_request`, `order_ground_transport`, `order_naval_unit`, `order_paradrop`, `fuel_shipment_request`, `move_units_formation`, `destroy_unit`, `skirmish_state`, `skirmish_update_intelligence`, `skirmish_archive_intelligence`. **Findings:** `set_game_speed` is DRIVER, not a world change: it scales how fast ticks arrive and never what a tick does, so it belongs to the bridge clock (S14) and a replay does not need it. `skirmish_state` is a read that also writes the player's intelligence memory, so a presentation read changes simulation state; the simulation must update that memory itself. `destroy_unit` and the two intelligence methods are called only by tests. `create_unit_with_type` is SETUP, but `main.gd` also calls it mid-match (engineers, the spawn menu), which S12 turns into content or a command. |
| S12b orders as commands (simulation side) | done | Five new command types (`QUEUE_UNIT`, `QUEUE_ROAD`, `DESTROY_SITE`, `SELECT_REINFORCEMENT_ZONE`, `REQUEST_REINFORCEMENT`), and the command post may now give structure orders (before only a construction unit could). Each order has a read-only refusal (`unit_order_refusal`, `road_order_refusal`, `structure_order_refusal`, `destroy_site_refusal`, `reinforcement_zone_refusal`, `reinforcement_request_refusal`, `fuel_shipment_refusal`: empty means accepted now) and an issuer that checks it and queues a command; when the command runs the same rules apply again, because the world can change in between. Issuing changes nothing; the next tick applies it, and the order is in the command log, so a replay contains it. 7 new tests (road, unit and structure, site, delivery selection and request paying once, the fuel refusal agreeing with the request, and identical hashes on every tick when orders are replayed). Legacy golden exact. **Re-classification:** `order_ground_transport`, `order_naval_unit` and `order_paradrop` already rode the queue (BUILD with a flag), so they are COMMAND, not BYPASS; BYPASS is 12, not 15. **Not done, S12c:** the bridge still calls the direct methods; it switches to these issuers next, with the one-tick delay and the 16-bit command positions, which GDScript and the Godot test scripts must tolerate. **New rule in practice:** the purity ratchet rejected the new code because it added `float`; positions in the new API are written `Coord` (`sim/src/simulation/coord.hpp`, one allowlisted `float` alias that Stage D flips to the fixed-point type). |
| S12c bridge on commands | done | The seven in-match bridge methods now queue commands: `queue_road`, `queue_faction_structure`, `queue_faction_unit`, `destroy_resource_site`, `reinforcement_delivery_select_zone`, `reinforcement_delivery_request`, `fuel_shipment_request`. Each answers from the simulation's read-only refusal ("accepted into the queue"), so GDScript keeps its boolean; the world changes on the next tick. A refused order's reason is kept for the HUD (a bridge-side string for deliveries, HUD text in the simulation for fuel). The bridge's `record_action` calls for these are gone; the commands are in the command log. BYPASS is now **5** (`move_units_formation`, `destroy_unit`, `skirmish_state`, `skirmish_update_intelligence`, `skirmish_archive_intelligence`), re-labelled S12d. **Behaviour changes:** an order takes effect one tick (50 ms) later; order positions are rounded to the command scale (about 1 m in the large theatre). **Godot:** `validate.py contracts` passes except the known infantry-description gap after three scripts were adjusted for the one-tick delay (`test_command_post.gd`, `test_skirmish.gd`, `test_audio_library.gd`; the Materials check now allows one tick of production spending, under 1 Material). Another 12 scenarios touching these orders pass. **Pre-existing failures, not from this slice:** `road_construction`, `reinforcement_delivery_smoke` and `airfield_fighter_ferry` fail identically with `main`'s own native library (checked by building `main` at `2a20c20` and running them with the same scripts); `ground_transport_routes` and `control_point_skirmish_smoke` print no result lines either way. One C++ test added for the transport-delivery path of the unit order. **Not done:** the S12 remainder (the 5 BYPASS, scenario set-up as content, the engineer approach rule, the road and settlement generator); see Findings. |
| S12d the last bridge bypasses | done | **BYPASS is 0.** The player's last-known intelligence record is now a simulation system (`PlayerIntelligence`, after VisionRefresh; 25 systems in the schedule) switched on with `track_player_intelligence`, which `Skirmish` does at start: an enemy in sight refreshes its record every tick, one that leaves sight becomes a stale record at its last-known position. It used to be updated by `skirmish_state()` whenever the presentation polled, so the record depended on how often the UI asked. `skirmish_state` is now a pure QUERY, and `skirmish_update_intelligence` and `skirmish_archive_intelligence` are gone (119 bound methods). The tracking switch is in the full-state bytes. A new DEBUG class covers the two developer hooks that change the world directly, `move_units_formation` (the scale-profile benchmark in `main.gd`, whose units come from `create_unit`; commands cap at 256 per tick and 3 m formation spacing, so it cannot be replaced one for one) and `destroy_unit` (validation scripts staging a loss): `check_bridge_methods.py` allows them only in test, capture, demo, profile and validation scripts (and `main.gd` for the one marked `dev+main:`) and ratchets their number at 2. Tests: a C++ test places contacts exactly (in sight, never in sight, own units, leaving sight, stale position kept, age grows), the schedule test pins the new system, 16 checker self-tests. Godot: `test_native_skirmish.gd` can no longer seed a fake contact, so it checks that every record's age and stale flag follow from its last-seen tick; `validate.py contracts` passes except the known infantry gap. Legacy golden exact. |
| S12e engineer builds in the simulation | done (simulation side) | The "get within 4 m, then place" rule is a command and a system. `ENGINEER_BUILD` (x,y = site, extra = what: a unit type below 100, a structure from 100, bit 16 = add to the list) records the engineer's builds in `OrderState::pending_builds` (a list per engineer, in the full-state bytes). A new `EngineerBuilds` system (after Prediction; 26 systems) works out where the engineer stands (7 m from a unit site; just past a structure's clearance plus 10 m, on the side it came from, as `main.gd` did), sends it there, and when it is within 4 m hands the order to the production line under the usual rules (`queue_structure` or `order_unit`). A row of builds is done in order; a new order that is not added replaces the list; a move, stop, attack, patrol, defend, harvest, return or install order to the engineer, or its death, drops it. `engineer_build_refusal` / `issue_engineer_build_command` follow the S12b pattern. 6 new tests (walks and places, a row in order, replace and cancel, a dead engineer, refusals, identical hashes on every tick) and the order-state byte checks cover the new field. Legacy golden exact. **Not yet done, S12f:** the bridge method and `main.gd` still use their own `pending_build_order` / `queued_build_orders` logic; they switch to this command and read the pending list for the queue markers. The site snapping (`_resolve_build_target`) and engineer spawn search (`_find_engineer_spawn`) are also game rules living in GDScript. |
| S12f bridge and main.gd on engineer builds | done | New bridge methods `issue_engineer_build` (COMMAND), `get_pending_builds` and `get_placed_builds` (QUERY; the second reads a log by cursor, so asking consumes nothing; 122 bound methods). `OrderState` gains a log of builds engineers handed to the production line (`placed_builds`, in the full-state bytes). `main.gd` no longer walks the engineer or polls for arrival: `_order_commander_to_build` and the Shift queue send `ENGINEER_BUILD`; `pending_build_order` and `queued_build_orders` are now a mirror of the simulation's list (a click shows its build at once as a prediction, and from the next tick the simulation's list replaces it) used for the queue markers and the ghost; `_sync_build_orders` also acts on the placed-builds log (the finished-structure view, the unit type to expect). Removed from `main.gd`: the approach and standoff computation, the arrival polling, the GDScript queue. **Godot:** `queued_builds` (34 checks, driving the real simulation to hand over three sites in order) and `skirmish_presentation`, `command_post`, `construction_preview`, `build_catalog` pass; `test_skirmish.gd` now steps a tick before reading the engineer's approach and stops the engineer to call off its own build before placing the airfield itself. A site now comes back rounded to the command scale (about a metre), so `queued_builds` allows 1.5 m (it failed intermittently at 0.5 m, depending on where the clicks landed). `validate.py contracts` passes except the known infantry gap. **Still in GDScript:** the site snapping (`_resolve_build_target`) and engineer spawn search; scenario set-up as content and the road generator are S12g. |
| S12g to S12i scenario set-up as content | **proposed, awaiting your decision** | `docs/architecture/scenario-format.md`: one data directory per scenario (`scenario.json`, `sites.json`, `power_grid.json`, `terrain.json`, `layout.json`, `settlements.json`) plus a Godot-side presentation file; `mow_content` loads it into definition structs and hashes it; `mow_sim` builds the initial world in a fixed order; the bridge gets `scenario_start` and a read-only `world_manifest`, and the 31 SETUP methods leave it. **Finding:** the public roads, settlements and every civilian building are generated in GDScript with Godot's `RandomNumberGenerator` and fed to the simulation through `add_public_road` and `block_civilian_area`, so the starting world is decided outside the simulation and changes where units can drive; making it deterministic changes the layout. Six questions for you are at the end of the document. |
| S12g definition structs, loader and `build_world` | done (approved format) | `ScenarioDefinition` and its parts (`sim/src/simulation/scenario_definition.hpp`, plain data in `Coord`); `rts::content::load_scenario` (`src/content/scenario_loader.*`) reads `data/scenarios/broken_strait/scenario.json`, `sites.json` and the power grid into them, with the map-size option as a scale; `Simulation::build_world` (`sim/src/simulation/world_builder.cpp`) builds the initial world in one fixed order (world and terrain, start, bases and engineers with the engineer search as data, starting stock, Materials sites then fuel depots, power grid, ports, then AI style, posts, victory, rules, routes and the assault). New data: `scenario.json` (v2, no display text), `sites.json` (merges the four Materials sites that were a GDScript constant with the six fuel depots). The terrain and power-grid files are referenced where they are for now (`../../../godot/project/scenarios/`); they move with S12i. **Proof of equivalence:** a test replays today's `main.gd` sequence from the old files in C++ and compares it to the content-built world: the full-state bytes are identical at tick 0 and the two matches stay identical every 50 ticks for 600 ticks with the AI running, so any drift between the old files and the new data fails the test. It also showed `_setup_economy_for_player_1` was a no-op (the first base takes entity id 1 and overwrites it), so the builder omits it. 6 new tests (loading, map scale, refusals with reasons, the equivalence, the 600-tick equivalence, the assault option). Legacy golden exact. **Not yet:** the generated layout (S12h), the bridge entry point and `main.gd` switch (S12i). |
| S12h deterministic layout generator | done in the simulation; **replaces the old layout only when `main.gd` switches (S12i); your look at the report is the gate** | `Simulation::generate_layout` (`sim/src/simulation/world_layout.cpp`; step 7 of `build_world`) makes the villages, public roads, village power feeders and civilian buildings from `layout.json` and `settlements.json` using PCG32 (streams: villages, extra roads, one per village) and whole-number draws (tenths of a metre, percent, permille, 65536ths of a turn). The tuning that was constants in `main.gd` (`PUBLIC_ROAD_*`, `GENERATED_SETTLEMENTS_*`, `SETTLEMENT_SPACING`, `FEEDER_*`, the 650/160/12 m building rules) is data. What it made is world state (`LayoutState`, in the full-state bytes), so the presentation will read it back instead of generating its own. Rules are as before: every point joins its five nearest neighbours by straight land roads, the shortest links that join separate groups are built, 20% of the rest close loops; villages keep 1.2 km from bases, sites, depots, ports, stations and routes; buildings keep 650 m from those, 160 m from routes, 40 m from roads, need level ground under the footprint, and block the ground they stand on; each village hangs off the nearest grid node by one line (steel from a station or across water). **Deviation from the proposal:** the generator lives in `mow_sim`, not `mow_content`, because it must ask the simulation whether a point is land and what the ground height is. **Before and after, Broken Strait at 40 km** (`tools/layout_report.py`, `docs/architecture/layout-before-after.svg`; old captured from the running game with `godot/project/capture_layout.gd`, new from `rts_layout_dump`): roads 59 to 67, total road 212 km to 264 km, buildings 215 to 244, village feeders 12 to 17, power lines 22 to 27. The skeleton is shared because the anchors are the same, so most trunk roads match; villages and their buildings differ. 8 tests: identical every time; another seed or map size differs; roads between 100 m and 9 km and a few networks; buildings on land and clear of bases, sites, ports, stations, routes and roads; buildings block ground; feeders each join by one line and add no route; a village draws only from its own stream; other map sizes (0.25, 0.5, 2.0) are valid and deterministic. Legacy golden exact (the S12g equivalence tests build without the layout). **Not yet:** the bridge entry point and `main.gd` switch (S12i). |
| S12i bridge and main.gd start through `scenario_start` | done | New bridge methods `scenario_start` (DRIVER: loads `data/scenarios/<id>/scenario.json` at the map-size scale, applies the AI style override, calls `build_world`) and `world_manifest` (QUERY: each side's base and engineer, the generated buildings as five numbers each, roads, villages, village feeders). `Simulation` gains `world_summary()` and the layout's `feeder_ids`, both in the full-state bytes. `main.gd` starts a skirmish with one call and only draws: the generators (`_spawn_public_roads`, `_civilian_clusters`, `_extend_power_grid`, the settlement and feeder constants), the engineer search, the starting-stock, site, depot, victory, assault and transport set-up calls are gone, and the power-grid and port views no longer feed the simulation. **16 SETUP methods left the bridge** (`configure_theater_landmasses`, `load_terrain_heightmap`, `add_public_road`, the three `economy_add_*`, `control_point_battle_reset`, `match_begin`, `ai_configure_assault`, `ai_set_style`, `forces_by_transport_set`, `configure_transport_route`, `port_add`, `ground_fuel_burn_set`, `power_add_node`, `power_add_line`); the rest were reclassified honestly (9 DRIVER, 15 DEBUG with a `dev:` or `dev+main:` note, 1 BYPASS; 108 bound methods; the DEBUG ratchet is now 15 and the BYPASS ratchet 1). **Deviations from the proposal:** `terrain.json` and `power_grid.json` stay under `godot/project/scenarios/` because Godot can only read inside `res://`; the old Godot scenario JSON stay as the presentation source and the S12g equivalence test is the drift guard. **Found while doing it:** `main.gd` still calls `reinforcement_delivery_configure` mid-match when the first airfield completes, a world change by a gameplay script that had been filed as SETUP; it is the one BYPASS (S12j: the simulation should configure the delivery zone itself). `test.gd` (the native-extension smoke script) counts as a dev script for the bridge checker. Verified: 13 CTests, legacy golden unchanged, purity and bridge checkers, Godot contracts, and the `native_extension_smoke`, `skirmish_presentation`, `match_flow`, `native_skirmish_match_to_result`, `audio_library`, `queued_builds`, `power_grid` and map-sizes scenarios (5 to 80 km) pass. |
| S12j the delivery opens by itself | done | The last BYPASS is gone. The scenario carries `economy.reinforcements.zone_radius` (1200, as `main.gd` passed); `build_world` turns it into a `DeliveryRule` (the player's faction and radius, in the full-state bytes). `Reinforcements` polls it each tick: while the delivery is inactive or rejected it tries to configure the zone, which says "AIRFIELD REQUIRED FOR REINFORCEMENTS" until the side's first airfield completes and then anchors the delivery to it; once open it is left alone so a delivery under way is never cancelled. `main.gd`'s `_activate_reinforcement_delivery_from_airfield` only notices the open delivery and shows it (the reason is empty before the first tick, so it keeps the default text). `reinforcement_delivery_configure` leaves the bridge (107 bound methods; BYPASS ratchet 0). The test world builder declares the same rule so the equivalence tests still compare like with like; a new test covers refusal before the airfield, opening one tick after it, not cancelling a delivery under way, and a scenario without a radius. **Behaviour change:** the zone opens within one tick (50 ms) of the airfield completing instead of on the next frame. Verified: 13 CTests (integration 475 passed), purity (no new `float` tokens), bridge checker, Godot contracts (only the known `BUILD_MENU_HOVER` gap), and the `skirmish_presentation`, `match_flow`, `native_skirmish_match_to_result`, `audio_library`, `queued_builds` and `native_extension_smoke` scenarios. `reinforcement_delivery_smoke` still fails at the airfield-pad check, as before. |
| S13a component data in the whole-state bytes | done | `sim/src/simulation/component_state.{hpp,cpp}`: a codec per component (18 types: Position, Velocity, Health, Material, Faction, Weapon, UnitData, GroundSteering, Aircraft, Airbase, Carrier, NavalVessel, RecoveryFacility, Recovered, Intelligence, Harvester, OffRoadWear, PortFacility), `write_components` (entities in ascending id; each is its id, a bitmask, then its components in a fixed order) and a bounds-checked `read_components` (refuses a short buffer, ids out of order, an unknown component bit or an out-of-range enum, and leaves nothing behind). The mask is the position in the fixed list, not the runtime component type id (those are handed out in first-use order, which differs between runs). `Simulation::write_full_state` now ends with the component data, so `full_state_hash` sees a unit's health, steering, aircraft status and so on. `unserialized_component_mask` reports any component the writer does not know; a test runs 400 ticks of the real scenario and requires it to be zero, so a new component type cannot be forgotten silently. Adding a field to a component means adding it to its codec and to `fill()/same()` in `tests/test_component_state.cpp`; a field added to a struct and to neither is not caught (no reflection in C++). 5 new tests. Legacy golden exact. |
| S13b readers and `Simulation::read_full_state` | done | Every manager gained `read()` next to its `write()` (power grid, ports, control points, reinforcement delivery, requisition, roads, terrain, territorial control, logistics, the three grids, the spatial index, the vision maps), each bounds-checked: a count may not claim more elements than bytes remain, an enum must name something, a table key must match the id in its row and not repeat. `Simulation::read_full_state(span)` mirrors `write_full_state` and is **all or nothing**: the bytes are first read into a scratch simulation, and the real one is touched only if that works (a refused save leaves it exactly as it was, proven on a live match); `load_error()` names the section that refused. **Found by the round trip, and fixed in the writer:** three things that I had listed as rebuilt were state, and a loaded match drifted without them: `vision_sources_` (finished structures add to it), `contact_grid_` and `radar_contacts_` (refreshed only every few ticks, so between refreshes they decide what units do). The vision maps' sampled terrain heights are written only in the window after a terrain change and before the next refresh, when they are older than the terrain; otherwise they are resampled on load. Tests (`tests/test_full_state_roundtrip.cpp`): read back writes the same bytes; **a loaded match tracks the original tick for tick for 400 ticks**; the same from six save points (so the periodic refreshes are caught mid-cycle); loading into a simulation that has played before leaves nothing of the earlier match; every short length, spread truncations, trailing bytes and 100 single-bit flips are refused or load whole and change nothing when refused; the stale-heights window. Legacy golden exact; no new banned tokens. |
| S13c versioned save container and files | done | `sim/src/simulation/save_game.{hpp,cpp}`: a save is the letters `MOWS`, a format version (1), the tick, the length and an FNV-1a 64 checksum of the state, then `write_full_state`. `load_from_bytes` refuses, with a message, a file that is too short, has the wrong signature, is **another version (the message names both versions; nothing is guessed at)**, has the wrong length or checksum, or whose header tick disagrees with its state, all before parsing; then the trial read must hash to what was written (so a reader that disagrees with its writer is caught before the simulation is touched). All or nothing, as in S13b. `src/content/save_file.{hpp,cpp}` writes to `<path>.partial` and renames, so a crash never leaves half a save under the real name. Same match, same bytes (two identical runs save identical files). The content hash a save should carry arrives with S25 and bumps the version; the fixed-point change (Stage D) will too, and old saves are expected to be refused then. 6 tests. |
| S13d replay format, recording and playback | done | `sim/src/simulation/replay_file.{hpp,cpp}` (`MOWR`, version 1): the setup (scenario id, map size, AI assault, AI style and difficulty overrides), every order that did not come from the AI, the last tick and its hash, a hash of the whole simulation every 100 ticks, and a checksum; another version, a bad checksum, orders out of order or a truncation are refused with a reason. `src/content/match_replay.{hpp,cpp}`: `start_world(setup)` (the one way a match is started from data; the bridge's `scenario_start` can use it at S14), `ReplayRecording` (call `tick_done` after each step, then `finish`), `play_replay` (builds the world, feeds the orders, compares every checkpoint and the end; a mismatch is a **desync with the tick number**) and file read/write (partial file then rename). **The AI is not recorded**: it is part of the simulation and plays the same match again from the same start, which the full-state hash proves tick by tick (the older `a_recorded_match_plays_back_exactly_with_the_ai_switched_off` could only compare the coarse legacy hash). An order from the AI side is told apart by its player id; a match where a human and the AI share a faction is not supported. **Decision:** the playback script and its cursor are no longer in the full-state bytes. They are how orders are supplied (like the network port), not the match, and a replay and the match it replays could not hash alike with them in. Tests: record 520 ticks with orders at three times, play back, every checkpoint and the end match, the replay applied exactly the original's orders; written, read and played back from disk; a changed order, a missing order, a wrong end hash and another AI style each desync (and name the tick); damaged files are refused. |
| S13e `mow_runner` and the end-to-end check | done | `tools/mow_runner.cpp` (target `mow_runner`, lands in `build/tools/`): `--scenario ID --ticks N` with `--map-km`, `--seed` (the layout generator's seed, the only randomness a match has outside the AI's own deterministic rules; recorded in the replay setup), `--ai-style`, `--ai-difficulty`, `--no-assault`, `--commands FILE` (one order per line: move, attack, stop, queue_unit, build, zone, request; `$engineer` and `$base` name a side's own), `--hash-every N`, `--save-at T --save-to FILE`, `--load FILE`, `--record FILE`, `--replay FILE`. Exit 0 done, 1 bad arguments or files, 2 a replay desync. `tools/check_runner.py` (CTest `runner_end_to_end`) drives the real program: same options give the same output, another seed or no orders gives another match, **a match saved in one process and loaded in another reaches the hash of the one that never stopped**, a recorded match replays with exit 0, a damaged replay is refused with exit 1, bad arguments and files are refused. Runs 200 ticks of the 40 km scenario in 0.17 s. **S13 is complete**: the deliverables are determinism (full-state hash identical every tick from the same setup and orders: `test_simulation_state`, the replay and runner tests), replay, save/load round trip and the headless runner; the cross-platform golden file is S27 as planned. Sanitizer runs of the new readers (the damaged-save fuzz in particular) are S27 as well; locally only MSVC Release has run them. |
| S14a frame clock out of the simulation | done | `src/bridge/frame_clock.{hpp,cpp}` (new Godot-free library `rts_bridge_core`): `FrameClock::advance(real_seconds)` turns wall time into whole ticks (`Simulation::step()` once per 50 ms owed), keeps the fraction of the next tick (`fraction()`), clamps a stalled frame to 250 ms, caps ticks per frame (default 9, which at the top speed keeps every fraction of every valid frame; a lower cap drops whole ticks, counted in `dropped_ticks()`), owns the game speed (0.25 to 1.75, forced to 1 and forgotten while hosting) and the last tick's wall time. **Gone from `Simulation`:** `update(ms)`, `set_game_speed`/`game_speed`, `tick_fraction`, `last_tick_ms`, the three pacing members and their bytes in the full state, `MAX_CATCH_UP_MS` and `<chrono>` (two purity allowlist entries deleted, three counts lowered). `step()` now calls the tick observer itself, so every driver is observed. The GDExtension keeps its method names (`update_simulation`, `set_game_speed`, `get_game_speed`, `get_tick_clock`, `get_simulation_tick_ms`) as adapters over one clock, reset on every new match. 201 test and benchmark call sites went from `update(50)` to `step()`; the few that passed a longer frame use `frame_ms` (`tests/drive.hpp`). **The legacy golden is unchanged (bit-identical)**; save and replay formats are now version 2 because the state bytes lost three fields, and version 1 files are refused with the usual message. 7 clock tests: one tick per 50 ms frame equals `step()` hash for hash over 300 ticks, 64 fps and 128 fps both give 20 ticks a second, fractions carry across frames, bad times and a stopped match run nothing, stall clamp and cap, every speed step (with long frames) against a reference run, invalid speeds and the multiplayer lock, tick timing. |
| S14b to S14d bridge session, snapshots, `main.gd` on the snapshot | done | New in `rts_bridge_core` (Godot-free, `src/bridge/`): `Session` (`submit_command`, `advance`, `poses`, `new_match`), `SnapshotHistory` and `capture`. **One capture per tick** turns the world into a struct of arrays (ids ascending, faction, unit type, x, y, heading, health, max health, flags airborne/moving/dead, approach pose), double-buffered as previous and current. `poses(ids, fraction)` blends each listed unit between them in C++ (shortest arc for headings; a jump of more than 60 units snaps; no past means the current pose); `take_added`/`take_removed` accumulate arrivals and departures across captures so a skipped frame loses nothing. A snapshot refreshes itself when a tick has run or `Simulation::entity_epoch()` (new, O(1), not state) says an entity was made or destroyed between ticks. `submit_command(player, type, ids, x, y, extra)` is the one way an order gets in (bad player, no units, a non-positive id or a NaN position are refused; the simulation judges the rest); `skirmish_command` forwards to it. New bridge methods: `advance` (DRIVER), `submit_command` (COMMAND), `presentation_poses`, `new_entities`, `removed_entities` (QUERY); `update_simulation` stays as the millisecond adapter. **`main.gd`:** `_process` calls `advance(delta)`; `_sync_unit_transforms` makes one `presentation_poses` call instead of three queries plus per-unit dictionary interpolation in GDScript (the `interpolation_from`, `simulated_poses`, `approach_poses`, `approach_from` dictionaries and `UNIT_SNAP_DISTANCE` are gone); `_sync_new_entities` and `_sync_vision` read `new_entities` and `removed_entities` instead of scanning the whole world every frame. **Deviations from the S14 text:** the combat and radio event calls are unchanged: they were already batched and cursor-based, so folding them into `advance` would only move the cursors. Legacy per-unit methods stay as adapters because test and validation scripts, `engine_audio.gd` (10 Hz) and the profile mode still call them: `get_unit_transforms`, `get_airborne_flags`, `get_aircraft_approach_poses`, `get_unpresented_entities`, `get_removed_entities`, `get_tick_clock`, `get_entity_ids`. Approach poses blend from the previous snapshot's pose, or the current one when there is none (the old code blended from the last valid pose ever seen). A teleport made outside a tick (a debug call) shows at the next tick instead of at once. **Behaviour:** the legacy golden is unchanged; the simulation is not touched by capture (a 300-tick test hashes a watched and an unwatched match equal every tick). 10 bridge tests (`tests/test_bridge_session.cpp`). |
| S15 geometry, terrain, spatial grid, road and off-road tables (a to d) | done; **golden approved and re-recorded 2026-11-26** | **The method:** `coord.hpp` gains `to_fixed`, `to_coord`, `is_finite`, `to_angle`, `to_radians`. A converted module keeps its state and does all its arithmetic in `Fixed` (angles from the trig tables) and speaks `Coord` (still float) only at its edge, so callers do not change until their own slice; S24 turns `Coord` into `Fixed` and the conversions into the identity. **S15a Terrain:** heights and world size are `Fixed`, interpolation is the same triangle split with multiply-before-divide (a position inside a cell is kept to 1/65536; 3.8 mm worst case on a slope of 2 at 40 km, where the old floats were about a centimetre). **S15b RoadNetwork and off-road:** segments, settings and progress are `Fixed`; roads join by squared distance (no square root); a 10 s road finishes on exactly tick 200; unit factors are an ordered map. **S15c SpatialGrid:** `Fixed` positions, cells found by exact integer floor division, "within radius" by squared distance; ordered cell map and an id-indexed table, so `unordered_map` and `std::sort` are gone from it; loading refuses a unit in the wrong cell, in two cells, or an absurd id. **S15d AirfieldApproach:** the quintic path, the distances and the clocks are `Fixed`, the angles come from the tables, nothing calls the C library; the curve is walked with t held to 24 bits (16 put the aircraft on a 0.08 m grid and failed the old test's 6.1 m per tick limit); bank is divided in two steps so the small curvature keeps its bits. `pose` stays `Coord` because the taxi code in `simulation.cpp` still writes it (it moves with S20). **Measured against the old floating-point original (kept in the test as the reference), four approaches from the north and south, headings toward and away, speeds 70 to 120:** path within 1 m over kilometres, altitude within 5 cm, heading within 0.17 degrees, bank and pitch within 0.003 rad, speed within 5 cm/s, landing within 2 ticks. **Saves and replays are version 3.** Purity: `<cmath>` gone from four files, `unordered_` and `std::sort` entries for the grid deleted, float counts down across seven files. 525 integration tests, 13 more than before S15. **Behaviour before and after (`python tools/golden_diff.py`):** all four golden scenarios end the same way (ai_match: tick 20000, 21 entities, draw; bare_battle: tick 800, 11 entities; logistics: tick 700, 43 entities; scripted_assault: tick 314, 30 entities, side 0 wins). Every fingerprint differs from tick 50, as expected: the hash covers every number, and the off-road wear constant 0.02 is 0.020004 in `Fixed`. `faction_balance` passes. **Approved:** the user approved this table on 2026-11-26 and `tests/golden/legacy-msvc-windows.txt` was re-recorded from this build (identical to the candidate that was reviewed). While a later slice awaits approval, `rts_legacy_golden --file` records a candidate beside it. |
| S16 pathfinding and flow fields | done; **the golden is unchanged**, so there is nothing to approve | `Pathfinding` holds the grid (cell size, origin, traversal costs) in `Fixed` and does all its arithmetic in `Fixed` or whole numbers. **Cells:** exact integer floor division; `coord.hpp` gains `to_fixed_floor`/`to_fixed_ceil`, so converting a position never moves it across a cell edge. **A\* and flow fields:** costs add up exactly (0.68 on a road is 0.679993), ties go to the lower cell in a strict total order; the flow-field cache is an ordered map, so the last `unordered_map` in the module is gone. **Line of sight:** crossing points are compared as exact fractions in 128 bits, with no rounding and no infinities. **Blocking:** circles and footprints use whole numbers. Callers are unchanged. Saves and replays are version 4. `<cmath>` and the pathfinding `float`, `double` and `unordered_` allowlist entries are gone (7 entries). **Behaviour:** all four golden scenarios have identical fingerprints at every sampled tick. **Checked against the old code, kept in `tests/test_pathfinding_fixed.cpp` as the reference:** line of sight agrees on all 30,000 random rays; on plain ground A\* picks the same path cell for cell; with road and rough-ground costs every route costs the same to within 0.01 and at least 80% are the same route; following a flow field from any cell is as short as the best path; circle and footprint blocking cover the same cells. **One deliberate difference:** the old `double` cell formula put a point a hair below the line at zero (within about 1e-13 m) one cell too high; the new one is exact. 9 new tests (534 integration tests in all). |
| S17 movement, steering, separation, formations and orbits | done; **golden approved and re-recorded 2026-11-26** | **Scope found:** the machine-to-machine risk in this code was the C library (`atan2`, `sin`, `cos`, `remainder`, `hypot`, `sqrt`), so S17 moves all movement arithmetic to `Fixed` and the trig tables: `assign_move_target`, formations, return-to-base distances, the steering and integration in `prediction_phase`, aircraft orbits, and `separate_ground_units` (separation, making room, going back). New `simulation/motion_math.hpp`: lengths from raw squares (exact to 1/65536; `Fixed`'s own `length` squares at 16 bits and calls a 2 mm vector zero), exact distance comparisons, per-tick steps (dividing by 20, so 100 m/s is exactly 5 m), radian and binary-angle conversions, and the orbit's turn per tick. The two `unordered_map`s in separation became a sorted (cell, unit) list and an ordered map. **As in S15 and S16, the state stays `Coord`** (positions, steering, orders) until S24 flips the alias. Fuel burn, off-road wear and materials keep their float sums, because rounding such tiny per-tick amounts to 1/65536 would cost up to 0.5%; only the distance they measure changed. They move with S20 and S21. **Behaviour, golden scenarios:** all four end the same way (ai_match tick 20000, 21 entities, draw; bare_battle tick 800, 11 entities; logistics tick 700, 43 entities; scripted_assault tick 314, 30 entities, side 0 wins). Fingerprints differ from tick 50. **Behaviour, crowded movement** (a temporary probe: 96 vehicles in two columns driving through each other, regrouping on one spot, then a patrol; run on the previous commit and on this one): for the first 2,200 ticks the median gap between the two builds is 4 mm and the largest 3 cm; from tick 2,240 the crowd settles differently and 14 of 96 vehicles end more than 10 m (at most 54 m) from where the old build put them, with the same packing density and the same 27 still moving. **Cause, traced by logging the search in both builds:** at tick 2240 both look for a free spot around the same neighbour, which is 1 cm apart between builds; the matching candidate overlaps a parked hull by 2.0 cm in the old build and clears it by 1.2 cm in the new one, so one tank drives aside in one and is pushed in the other. It is a threshold decision, not a rule change. **`faction_balance` passes before and after:** scores Elite/Mass 0.059 to 0.044, Elite/Industrial -0.089 to -0.077, Mass/Industrial 0.094 to 0.090 (limit 0.12); single engagements can go the other way (Elite against Mass at 500 m did). 6 new tests compare the movement math with the C library (540 integration tests in all). **Approved:** the user approved these results on 2026-11-26 and the golden was re-recorded from this build (byte-identical to the reviewed candidate). |
| S18 combat, projectiles, weapons and altitude bands | done; **golden approved and re-recorded 2026-11-26** | **A decision first.** The float countdown (`-= 0.05f` a tick) ran one tick long for 7 of the 13 reload times in the unit data (0.25 s took 6 ticks, not 5; 1.2, 1.3, 1.5, 1.8, 2.0 and 2.2 s likewise), and a 3 s shell flew 61 ticks. **The user chose (2026-11-26) to keep today's timing.** Reloads and shell ages are now whole ticks; `combat/legacy_timing.hpp` is the only place the old count lives, and says how to switch to the data's timing (a balance change of its own, or S25 can write tick counts into the data). **Converted:** fire control (nearest target by exact squared distance, ties to the lower id), the target index, lead-shot interception (written as t² + 2pt + q so a distant fast target cannot overflow), muzzle direction, shell flight (worked from milliseconds, so 200 m/s is exactly 10 m a tick), the swept hit test and blast radius. **Kept as float until S24**, as plain additions that every machine rounds alike: health, damage, formation strength and positions. Saves and replays are version 5 (whole-tick reloads and shell ages). **Behaviour:** `faction_balance` output is **identical** to the S17 build, down to every engagement. `bare_battle` has identical fingerprints. The other three golden scenarios end the same way, and their fingerprints differ only because the skirmish checksum hashes shells in flight: built with shells left out of the checksum (a temporary patch in both builds), **all four scenarios are identical at every tick**, and across all 11,252 shell samples the shells exist on the same ticks for the same side, within 1.3 mm and 0.00002 m/s. 6 new tests: the reload table and 5,000 odd values against the old countdown, firing ticks and shell lifetime in play, hits just inside and outside the blast, nearest-target choice in 300 random worlds, 20,000 lead shots against double precision (546 integration tests in all). **Found, not fixed (outside this slice):** `src/mod/mod_manifest.cpp` gives a mod unit its attack range as damage and its damage as range. **Approved:** the user approved these results on 2026-11-26 and the golden was re-recorded from this build (byte-identical to the reviewed candidate). |
| S19 vision, fog of war and intel | done; **the golden is unchanged**, so there is nothing to approve | `VisionMap` holds terrain heights in `Fixed` and does its sight lines in whole numbers: ray directions come from the trig tables (not from turning one ray into the next with `std::cos`/`std::sin`, which let error build up); "above the crest in front" compares two slopes by cross-multiplying, with no division; the sky circle and every range test (visible enemies, vision sources, a unit near a spot) compare squared distances exactly; the contact grid and radar contacts find cells by exact floor division. Saves and replays are version 6. `<cmath>` is gone from `vision_map.hpp`; `sighting_log.hpp` and `intelligence.hpp` hold plain data and stay until S24. **Performance, measured with `rts_intel_benchmark` (1,000 moving units, 100 ticks, MSVC Release):** the first, straightforward conversion was about 3x slower on vision ticks (p95 8.3 ms against 2.9). Walking each ray in cell units with 32 fraction bits (a 75 m step is exactly three quarters of a cell, so a sample's cell and blend are shifts) and using raw integers in the sample loop brought it to **p95 2.65 ms and average 1.11 ms, against 2.89 and 1.15 before: slightly faster than the float code.** **Behaviour:** all four golden scenarios are identical at every sampled tick. **Against the old float map, kept in `tests/test_vision_fixed.cpp`:** 360 observers on flat and hilly ground saw 127,975 cells; **1 ground cell differs** (a sample within millimetres of an edge) and no sky cell. 3 new tests (549 integration tests in all). |
| S20 logistics, fuel runs, aircraft and recovery | done; **the golden is unchanged**, so there is nothing to approve | **What was converted:** every call that can differ between machines (`hypot`, `atan2`, `sin`, `cos`) in `logistics.cpp` and in the logistics parts of `simulation.cpp`: safe-return routes and the nearest recovery facility, ground transport and sea delivery, paradrop run-in and scatter spiral, sea landing spiral, fuel depot captures and fuel shipments, recon stations, heading home for fuel, airfield taxiing, the approach velocity, defend-area orders, and `get_unit_heading` (missed by S17). `sqrt`, `floor` and `ceil` are exact under IEEE and were only replaced where it removed `<cmath>` (now gone from `logistics.cpp`). The three `std::sort`s there are marked as total orders. **Open decision for S24: fuel, materials, endurance and wear are still float sums.** They are plain arithmetic that every machine rounds alike, but rounding such small per-tick amounts to 1/65536 would cost up to 0.5% (a 0.003-per-metre burn becomes 0.0030060). Before `Coord` becomes `Fixed`, these quantities need a finer type (32 fraction bits, or integer milli-units). **Still using the library and left to their slices:** ports (S22), site captures, engineer builds and roads (S21), power work (S22). The two logistics caches remain part of the saved state, as before. **Behaviour:** all four golden scenarios are identical. Because those barely touch this code, a temporary probe ran sea, road and rail delivery, three paradrop squads, fuel by air and sea, a depot capture, a recon flight and a fighter that went home on low fuel, flew the approach, landed and taxied (9,000 ticks), on the previous commit and on this one: all 6,079 unit samples agree except the paradrop squads' touchdown spots, 1 mm apart; aircraft states, deliveries, losses and resources are identical. 2 new tests (551 integration tests in all). |
| S21 economy, production, research and requisition | done; **the golden is unchanged**, so there is nothing to approve. Much smaller than planned | **What was converted:** the calls that can differ between machines in the building and economy code: taking a material site, the spot where an engineer stands to build, road checks, public and queued roads and paving a finished road, and the four `std::lerp` calls (now `motion::along`; the library's formula is its own). Also the straight return run of an aircraft heading for a flight deck, in the combat phase, **which S20 missed**. The production module itself had no such calls; it only lost `<cmath>`, and its sorts are marked as total orders. **Still float:** resource stocks, build progress and costs, which are plain arithmetic and wait for the same finer type as fuel (see S20) before S24. **Still using the library and left to their slices:** ports and power work (S22), the AI (S23). **Behaviour:** all four golden scenarios and the faction balance output are identical. A temporary probe on the Broken Strait map ran eight structure orders (four needing earthworks, one given by an engineer standing on the site), a queued and a public road, two material site captures (one called away), a delivered fighter, and three flight-deck returns (9,000 ticks), on the previous commit and on this one: all 8,530 unit samples are within 2.1 mm; the ticks engineers finish on, aircraft states, costs, resources and roads are identical. The probe did not compare a unit build order (it uses the same standoff code). **Found, not changed:** by the code, a return order for a VTOL is accepted but does not send it anywhere, because both return routes take conventional aircraft only. 2 new tests (553 integration tests in all). |
| S22 territorial control, power grid, ports and control points | done; **the golden is unchanged**, so there is nothing to approve. Small, like S21 | **What was converted:** the calls that can differ between machines: port capture, sea lanes, picking a port and a port target, cargo coming ashore, repairs at a port, power line lengths, samples and nearest points, and the spots a unit works from at a station or line (the ring around a station is now eight exact eighths of a turn). Control points, reinforcement delivery and territorial control made no such calls; they only lost `<cmath>`. Territorial control's `std::unordered_map` is now a `std::map`; saved bytes are the same, since they were already written in id order. **Still float:** hold timers, repair countdowns, port hit points, capture progress and construction progress. They are plain arithmetic and wait with fuel (see S20) for S24. **Still using the library:** only the AI (S23). **Behaviour:** all four golden scenarios and the balance benchmark output are identical. A temporary probe on the Broken Strait map ran port captures (one contested, one from the edge of the circle), a port damaged, destroyed and rebuilt, five tanks landed from the sea and a warship built, an enemy ship passing through a sea lane, an enemy picking a port as a target, power stations and lines taken, cut and repaired, one job called off, and a control point battle won (12,000 ticks), on the previous commit and on this one: all 600 samples of port, grid and battle state are identical, the 15,477 unit samples are within 0.5 mm and the line geometry within 0.02 mm. One line's repair time differs by 0.00001 s. 2 new tests (555 integration tests in all). |
| S23a AI math | done; **the golden is unchanged**, so there is nothing to approve | **What was converted:** the AI's calls that can differ between machines: picking a port to repair or take, paratroop distances and drop points, and the rings it searches for an airfield site (`motion::turn_fraction`). With this, no call whose result depends on the C library is left in `mow_sim`. Plain `float` arithmetic remains until S24, and identical results across platforms are untested until S27. **Behaviour:** all four golden scenarios are identical. A temporary 24,000-tick AI match on Broken Strait gave, on the previous commit and on this one, the same airfield site, 39 sea orders, 7 waves, 4 paratroop drops, port choices (including a damaged port to repair), funds and fuel, and identical positions in all 32,317 unit samples. 1 new test (556 integration tests in all). |
| Number type for amounts (decided before S23b) | done: `mow::sim::Amount`, approved by the user; **nothing uses it yet**, so behaviour is unchanged | A signed 64-bit count of millionths (range about 9.2e12), saturating, with a 128-bit product for `amount x Fixed`, `share` (a price charged tick by tick adds up exactly), `per_tick`, and conversions to and from `Fixed`. **Why:** today's `float` stores charge inaccurately: in the real simulation the same 5.4 km trip took 21.76 fuel with 3,000 in store and 20.82 with 9,000 (about 4% less); a model with constant slow speeds gives errors up to 100%. `Fixed` (1/65536) is 8.4% low on a 0.001 per second rate. Millionths hold every decimal in the game data exactly; binary Q31.32 was the alternative. **Plan:** materials, fuel, depots, sites, costs, use rates, aircraft and ship supplies, health and damage move to `Amount` in S24; timers and progress become whole ticks. 9 new tests in `sim/tests/test_amount.cpp`. |
| S23b time in whole ticks | done; **the golden is unchanged**, so there is nothing to approve. **Save and replay format 7** (older files are refused) | **Timers are now tick counts:** port holds, reinforcement delivery, the control point hold, power line repairs, runway operations, aircraft airborne time and its limit, recon loiter, and the AI's decision timer. `ticks_covering` gives a countdown the tick the old 50 ms countdown ended on. The AI's decision interval is the nearest whole tick (the shipped difficulties are exact; a saved interval of zero is refused). **No update takes a time delta:** one call is one tick, with `kTickMs` and `kTickSeconds` where the legacy arithmetic still multiplies. The one exception is the network interface, which times out in milliseconds until S26. The unused `SystemManager` and `TickManager` were deleted. The Godot bridge keeps its millisecond keys, worked out from the counts. Fuel shipment and return flight times stay `float`: they are estimates recalculated from distance, not timers. **Found, kept as it was, and open for S24:** two progress bars are `float` sums that fall just short on the exact tick, so a forward operating base takes 201 ticks instead of 200 and one unit takes 101 instead of 100 to capture a control point. An old test hid the first by passing 5-second steps. **Behaviour:** all four golden scenarios match. A temporary 24,000-tick Broken Strait match with the AI playing ran every converted timer on the previous commit and on this one, checking every tick: the output is identical, byte for byte. 2 new tests (558 integration tests in all). |
| S24a-1 resources in `Amount` | done; **the golden is unchanged**, so there is nothing to approve. **Save and replay format 8** (older files are refused) | **Converted:** store balances and capacities, depot and site stocks, extraction, unit, structure, road, delivery, shipment and repair prices, construction charges, ground vehicle fuel and the unit supply (`Material`) component. The AI budgets in `Amount`. A job paid for as it is built is charged a share of its price as it advances (`pays_as_built`, `paid_metal`, `paid_fuel`), so the charges add up to exactly the price; build progress itself is still a `float`. Unit data and map values still load as `float` and convert at use, which is exact for today's whole numbers and short decimals; reading them as decimals belongs to S25. **Fixed:** the same ten-minute drive was charged 21.76, 21.73 or 20.82 fuel with 3,000, 5,000 or 9,000 in store (21.629 due); it is now 21.628 each time. An airfield built from a large store cost 600.46 of 600; it now costs 600. **Behaviour:** all four golden scenarios and the balance benchmark output are identical. A temporary 24,000-tick AI match with ground fuel on gave the same 315 events on the same ticks and identical positions in all 54,579 unit samples; only the balances differ: at the end the AI held 31,087.00 materials instead of 31,087.94 and 2,533.46 fuel instead of 2,541.44. 4 new tests (561 integration tests, and one more `Amount` test). |
| S24a-2 aircraft and ship supplies in `Amount` | done; **the golden is unchanged**, so there is nothing to approve. **Save and replay format 9** (older files are refused) | **Converted:** aircraft fuel, materials, ammunition and burn rates; ship fuel and burn rate; airbase and carrier tanks and magazines; servicing; safe-return fuel and materials estimates (no way home is `Amount::max()`, shown as infinity) and their cache; the reserve at which a plane turns for home. Unit data still loads as `float` and converts at unit creation. **Found and fixed in `Amount` itself:** `amount * 0.25f`, `Amount::from_int(0.5f)` and `from_ratio` with decimals compiled and silently cut the decimal to a whole number (one converted test set a tank to zero). All three now take whole numbers only, with compile-time checks. No game code did this. **Fixed:** ships with 100,000 fuel and a 0.001 per second burn (the freighters and two patrol boats) never used any, because a `float` that large cannot record the burn; a jet with exactly 100 seconds of fuel ran dry one tick late. **Behaviour:** all four golden scenarios and the balance benchmark output are identical. A temporary 24,000-tick AI match with flight deck servicing, a recon flight, a jet flying until dry and ships at sea gave, on the previous commit and on this one, identical positions in all 55,232 unit samples and identical resource balances. Of 316 events, one differs: that jet is lost on tick 2005 instead of 2006. Aircraft supplies differ by at most 0.005; the large-bunker ships now show their burn (at most 0.27). 2 new tests, and the flight deck refuelling tests now require exact amounts (563 integration tests). |
| S24a-3 health and damage in `Amount` | done; **the golden changed and was re-recorded with your approval**. **Save and replay format 10** (older files are refused) | **Converted:** health, weapon damage, shells and fire solutions, infantry formation strength, port hit points and repair, and the AI's retreat and port repair thresholds. Weapon damage is read from unit data as the exact decimal (`amount_from_data`): as a `float`, 77.6 is already 77.599998. The old network snapshot keeps its own copy of the old health layout (S26). **Fixed:** `float` health could survive its lethal shot: a 8,100 hit point brigade still had 0.059 after 750 shots of 10.8. **Kept, not fixed:** units from mods have damage and range the wrong way round; the fix is on another branch and will need `to_amount` around the damage when merged. **Golden:** all four scenarios keep their final tick, entity count and result (ai_match 20000/21/draw, bare_battle 800/11/playing, logistics 700/43/playing, scripted_assault 314/30/side 0 wins). Their fingerprints differ from tick 100, 50, 350 and 200. With health fingerprinted to the nearest 0.01 on both builds, all four are identical on every tick, so the only change is in health's last digits. The balance benchmark output (15 fights, scores and survivors) is identical. A temporary 24,000-tick AI match with a 42-unit ground battle gave the same 360 events on the same ticks (deaths included), identical positions in all 63,050 unit samples and identical resources; health differs in 3,619 of 66,050 samples, by at most 0.040 (a formation near 3,600). 2 new tests (565 integration tests). |
| S24b-1 unused old code removed | done; **the golden is unchanged**, so there is nothing to approve | **Removed:** 34 uncalled plain C functions in `simulation.cpp`; 29 bridge methods that were never bound to Godot, with 32 unused declarations and one repeated one in `gd_extension.cpp`; four headers nothing included (`gd_extension.hpp`, `damage.hpp`, `vtol.hpp`, `combat_api.h`); and three `Simulation` helpers only that code called (`update_economy`, `issue_patrol_commands`, `issue_requisition_commands`). Patrol and requisition orders themselves are unchanged and still go through the one command route. **Kept:** 18 C functions that only the AI, economy and logistics tests call, and five bound bridge methods no script calls (`validate_engineer_placement`, `ai_styles`, `paradrop_refusal`, `submit_command`, and `send_visual_pack_handshake`, which is only looked up). Four unused declarations went from `test_logistics_visibility.cpp`; no test changed. **Checked:** the full build with the bridge, 14 CTests (golden and balance among them), 565 integration tests, the 6 standalone simulation tests and the purity check pass; Godot is unchanged at 33 of 37 scenarios clean, with the same four earlier failures. Allowlisted purity exceptions fell from 1,786 to 1,697. |
| Fix: the layout report tool | done | `rts_layout_dump` had printed `nan` or zeros for every road since S15b made roads `Fixed`: it passed the values straight to `printf`, and no test ran it. It now converts them, and a new CTest (`layout_dump_prints_a_layout`, `tools/check_layout_dump.py`) runs it and checks the layout; the check failed on the old tool. Five health prints in `test_combat.cpp` had the same fault since S24a-3 (their assertions were unaffected). A temporary build that type-checked every `log_message` call found no others. 15 CTests. |
| S24b-2 floats written as `Coord` | done; **the golden is unchanged** | **The check first:** `Coord` is `float`, so renaming would have hidden about 1,500 uses from `check_sim_purity.py`. It now counts `Coord` as float (two self-test cases failed before). That raised the baseline from 1,618 to 2,169 uses, because 551 `Coord` uses in converted modules had never been counted. **Then the rename:** 1,536 uses in 54 files; a script check confirms the only differences are the spelling and the include of `coord.hpp`, and every per-file count stayed the same with no allowlist edit. `float` remains where it means the 32-bit format: the `put_f32`/`get_f32` save helpers, the old network code (S26) and the alias itself. **A trap closed:** `std::numeric_limits<Fixed>::infinity()` would have compiled and answered zero, and 26 searches use infinity as "nothing found yet"; `numeric_limits<Fixed>` and `<Amount>` no longer compile (a test that failed before). **Checked:** full build with the bridge, 15 CTests, 565 integration tests, 6 standalone tests; the golden matches. |

Known limits of the S1 recording: the AI-match scenario ends in a time-limit draw (21 entities left), and the scripted-assault scenario ends at tick 314 with a win, so late-match behavior is lightly covered. Add scenarios before any step that touches code they do not reach.

Companion to `docs/architecture/audit.md` (the evidence for everything below)
and `CLAUDE.md` (the rules this work is governed by).

## 0. The shape of the plan in one paragraph

The code is closer to the target than a first look suggests: the simulation
already has no Godot includes, no RNG, no threads, a fixed 50 ms tick, a command
pipeline, a replay format and a checksum exchange. What is wrong is (a) the
simulation library also contains sockets, files, a renderer and clocks, (b) all
arithmetic is `float`, (c) state is scattered across manager classes and
unordered maps, so it cannot be hashed or saved whole, and (d) the Godot bridge
and GDScript still mutate the world directly in places. The plan therefore
separates the work into two kinds. **Structure changes** (stages A, B, C) are
meant to leave gameplay *bit-identical*, and we prove it. **Arithmetic changes**
(stage D, float to fixed-point) *will* change values slightly and need your
sign-off per slice. Doing structure first means the arithmetic work happens
inside a clean, tested boundary, and means cross-machine determinism is only
claimed once it can actually be true.

## 1. Target layout, mapped from today's

New top-level folders are `sim/`, `content/`, `bridge/` and `net/`. Existing
folders are removed as they empty. `data/` and `godot/project/` stay where
they are.

| Target | Today | Notes |
|---|---|---|
| `sim/` (`mow_sim`, static lib, own `CMakeLists.txt`, standalone-configurable) | `src/ecs`, `src/simulation` (rules part), `src/combat`, `src/logistics`, `src/production`, `src/pathfinding`, `src/spatial`, `src/ai`, `src/ecs/components/*` | Subfolders by DDD module: `sim/economy`, `sim/combat`, `sim/pathfinding`, `sim/fog`, `sim/production`, `sim/ai`, `sim/logistics`, `sim/territory`, `sim/ecs`, `sim/math`, `sim/core` (tick, schedule, commands, hash, serialize, rng). `src/production` becomes Economy and Production. `src/logistics` is split between Logistics (air, fuel, recovery) and Economy. |
| `sim` command types and wire codec | `src/network/types.hpp` (`InputCommand`), `buffer.*`, `serializer.*` (command part) | The command definition and its byte encoding are part of the simulation's public contract. The transport is not. |
| `sim/math` | new | Fixed-point type, table sin/cos/atan2, integer sqrt, PCG32. |
| `content/` (`mow_content`) | `src/data/json_parser`, `src/content_id`, `src/mod`, `src/map`, the loaders in `src/ecs/components/factions.cpp`, `src/simulation/{skirmish,road_network,off_road,terrain}.cpp` file-reading parts, `src/util/environment.cpp`, `src/stats` (match history file) | May use filesystem and a JSON library. Produces plain definition structs plus a content hash. Parses decimals exactly (never `strtod`). |
| `bridge/` (`mow_bridge`, the only godot-cpp user) | `gdextension/` (`gd_extension.cpp`, 121 bound methods) | Owns the time accumulator, command queue, snapshot buffers. |
| `net/` (`mow_net`) | `src/network/{network_manager,tcp_transport,discovery,socket_compat,impl}`, `src/replay/` (file I/O) | Moves commands and hashes between peers. Does not read game state. |
| `tools/` | `benchmark/`, `tools/*.py` plus new `tools/mow_runner` (headless match), `mow_replay`, `mow_determinism` | None needs Godot. |
| `tests/` | `tests/*.cpp` | Sim-only tests move to `sim/tests/` as their module moves; tests that need content or net stay in `tests/`. |
| Removed | `src/gdextension/` (not built), `src/render/` (dummy renderer, glm), `test_dl*.cpp` | glm leaves the project with `src/render`. |

Build targets and allowed dependencies:

```
mow_sim      -> (standard library)
mow_content  -> mow_sim, JSON parser (in repo)
mow_net      -> mow_sim
mow_bridge   -> mow_sim, mow_content, mow_net (optional), godot::cpp
tools/*      -> mow_sim, mow_content, mow_net
tests        -> whichever layer they test
```

`rts_simulation` (today's single library) survives as a **shrinking legacy
target** that links `mow_sim`, until its last file moves. That is how the game
stays buildable and playable at every step.

## 2. How the build keeps Godot out of `mow_sim`

Three independent layers, so one mistake cannot defeat all of them:

1. **Its own CMake project.** `sim/CMakeLists.txt` declares
   `project(mow_sim LANGUAGES CXX)` and works when configured alone:
   `cmake -S sim -B build-sim`. That configure has no `FetchContent`, no network,
   no godot-cpp and no glm, so a Godot include simply does not resolve. The
   root `CMakeLists.txt` adds it with `add_subdirectory(sim)` **before** the
   `FetchContent_MakeAvailable` call, and the global
   `include_directories(${CMAKE_SOURCE_DIR}/src)` (which today leaks `src/` to
   every target) is replaced by per-target includes. `mow_sim` links nothing
   (`target_link_libraries` has no entries) and its include path is only
   `sim/include` and `sim/src`.
2. **A negative compile test.** A CTest target compiles
   `sim/tests/negative/includes_godot.cpp` (which does
   `#include <godot_cpp/godot.hpp>`) with `mow_sim`'s exact flags and include
   paths, and passes only if the compile **fails**. A second one checks
   `<random>`-style bans are caught by the script below.
3. **A banned-token script**, `tools/check_sim_purity.py` (Python 3, already
   used by the repo), registered as a CTest and runnable alone. It strips
   comments and string literals, then fails with file, line, token and a
   one-line reason for: `godot`, `godot_cpp`, `<random>`, `<chrono>`, `rand(`,
   `srand(`, `time(`, `float`, `double`, `unordered_`, plus `<cmath>`,
   `<filesystem>`, `<fstream>`, `<iostream>`, `<thread>`, `<mutex>`,
   `getenv`, and `std::sort` (which must carry a trailing
   `// total-order` comment, a human-checkable marker the script can verify
   exists).
   Exceptions live only in `sim/purity_allowlist.txt`, one line each: path or
   glob, token, **maximum count**, reason, and the stage that removes it. It is
   a **ratchet**: the count may only go down, a new file with a banned token
   fails, and the file must reach zero float entries at the end of stage D.

Compile flags on `mow_sim`: `-Wall -Wextra -Wconversion -Wshadow -Werror
-fno-fast-math -ffp-contract=off` (GCC/Clang) and `/W4 /WX /fp:strict`
(MSVC; `/fp:strict` also stops contraction). Then, once stage D ends, `-Wfloat-equal`
and `-Wdouble-promotion` guard against floats creeping back.

## 3. The ECS: choice and the ordering guarantee

**Recommendation: a minimal in-repo ECS.** About 500 lines, replacing
`ComponentManager`. The existing core is already about 600 lines and small
enough that owning it costs less than adapting a library to our rules.

**Why not EnTT or flecs.** The decisive reason is the ordering requirement.

- *EnTT* is header-only, mature, fast and MIT licensed. But a view iterates the
  *pool's dense array*, which is in insertion order and is reshuffled by
  swap-and-pop on removal. Two machines with the same command history agree, but
  a state **loaded from a save** has a different history from the uninterrupted
  run, so it iterates in a different order, and anything order-sensitive
  (first-to-claim, tie-breaking) then differs. That would break the
  save/load round-trip test by construction. The cure is sorting every view by
  entity ID, or never relying on pool order, and either defeats most of the
  reason to use the library. We would also still write the same deterministic
  wrapper around it.
- *flecs* is a C library with its own scheduler, threading and internal hash
  tables. Hard to prove order-stable, and a heavy dependency for ~35 component
  types.
- *Own ECS*: we control iteration order, memory layout and serialization
  directly, and there is no third-party behavior to audit for determinism.

**How the order is guaranteed.**

1. An entity ID is `index (24 bits) + generation (8 bits)`. New IDs take the
   **lowest free index**, found from an ordered free list that is part of the
   saved and hashed state. The next ID is therefore a pure function of state,
   not of history. (Today's code recycles from a plain `vector` free list; its
   behavior is characterized first, see S8.)
2. Each component type has a **paged array indexed by entity index** plus a
   presence bitset. There is no swap-and-pop. Removing a component clears a bit.
3. `world.view<A, B>()` walks the AND of the presence bitsets one 64-bit word at
   a time in **ascending index order**. The order depends only on which
   entities have which components, never on how the state was reached.
4. Structural changes (create, destroy, add or remove component) made while a
   system runs are queued and applied at the end of that system, in queue order.
   No iterator is invalidated and order is unchanged.
5. Component type IDs are an explicit list in one header, not registration
   order. Serialization and hashing walk that list.
6. **One schedule.** `sim/core/schedule.cpp` holds the array of systems in the
   order they run each tick. A test records the list of names and fails if it
   changes without being updated, so reordering is always a deliberate,
   reviewed event.
7. Anything that is not a component (resources, the RNG, the tick counter, the
   free list, diplomatic and match state) is a **world resource** with a
   serializer, listed in one place, so "all state is hashed" is checkable by a
   test that fails if a resource has no serializer.

Cost: sparse components use memory proportional to the highest entity index,
mitigated by paging (4,096 entries per page, allocated on first use). With a
2,000-unit-per-player cap and tens of thousands of entities that is small. We
will measure with the existing `rts_scale_benchmark` before and after
(see S8). If profiling ever shows this layout is the bottleneck, the narrow
`view<>` API means EnTT can be swapped in behind a stable-order wrapper.

## 4. Fixed-point math design

Decision needed from you (open question 1). Recommendation:

- **Type.** `Fixed`: a signed `int64_t` raw value with **16 fractional bits**
  (Q47.16). Resolution about 15 micrometres. Range about plus or minus 1.4e14.
  One game metre is `1 << 16`. Time is not Fixed: it is whole **ticks**
  (`uint32_t`), 20 per second, a constant defined in one place.
- **Why 64-bit.** The largest map is 26 km. A squared distance on it is
  6.8e8 m², about 4.4e13 raw, which does not fit a 32-bit Q16.16 even though a
  position (plus or minus 13 km, raw 8.5e8) does. A difference of two positions
  can also overflow a 32-bit value. 64-bit removes that whole class of bug at
  the price of 8 bytes per scalar. The bridge converts to `float32` when it
  fills snapshot buffers, so Godot never sees `Fixed`.
- **Multiply.** `(a * b) >> 16`. Fast path when both operands have magnitude
  below 2^31 raw (about 32 km), where the 64-bit product cannot overflow.
  Otherwise a portable 64x64 to 128-bit product (split into 32-bit halves, no
  `__int128`, which MSVC lacks) with **saturation** at the type's range. Right
  shift is arithmetic and **rounds half away from zero**, specified and tested.
- **Divide.** `(a << 16) / b` through the same wide path; division by zero
  returns a documented saturated value and is covered by a test (commands and
  data can never crash the simulation).
- **No signed overflow anywhere.** Add and subtract use unsigned arithmetic and
  convert back, or saturating helpers. UBSan runs in CI to prove it.
- **Trigonometry.** Angles are a 32-bit **binary angle** (a full turn is 2^32).
  `sin`/`cos` use a 4,096-entry table with linear interpolation; `atan2` uses
  octant reduction plus a table; `sqrt` is an integer routine on `uint64`
  (bit-by-bit or Newton with fixed iteration count). The tables are generated
  once by `tools/gen_trig_tables.py` and **checked in as source constants**, so
  nothing at run time calls libm. A test checks the tables against their
  defining properties (symmetry, `sin² + cos² ≈ 1`, monotonicity).
- **Distances and ranges.** Prefer comparing squared distances (no sqrt).
  `hypot` (57 uses today) becomes `distance(a, b)` using the integer sqrt only
  where a real length is needed.
- **Data in, exactly.** `mow_content` parses a JSON number token into a decimal
  mantissa and exponent and converts to `Fixed` with exact integer arithmetic and
  the documented rounding rule. `70.3` damage becomes the same raw value on every
  machine. Per-second rates (speed 11 m/s) are converted to per-tick values at
  load, once.
- **Where float is still allowed.** `bridge/`, `godot/`, and tools that only
  display. They never write back.

## 5. The ordered migration steps

Rules for every step: separate commit (or short series); the build stays green
and the game stays runnable; tests added or updated in the same commit; run the
full CTest suite and the relevant `tools/validate.py` scenarios before moving
on; **stop and tell you** if a step proves wrong or larger than planned.

**Characterization before every move.** Stage A builds a harness that records,
for a fixed set of scenarios, the per-tick `Skirmish::checksum()` plus a summary
(winner, final tick, unit counts, resources). Before a slice moves, we check the
recording already covers the code the slice touches; if not, add a scenario that
does. After the move the recording must match exactly (stages B and C) or, in
stage D, match within a tolerance **you approve** (see 6).

### Stage A: safety net and scaffolding (no gameplay code moves)

- **S0. Baseline.** Build on MSVC in the worktree, run CTest and the
  `contracts` validation, record counts. Resolve the uncommitted infantry work
  in the primary checkout first (open question 4): it edits the same files the
  next stages touch.
- **S1. Legacy characterization harness.** `tools/legacy_golden`: at least
  four scenarios (the checked-in skirmish scenarios, an AI versus AI match, a
  command-driven build and move script, a logistics and paradrop script),
  recorded to `tests/golden/legacy-<platform>.txt`, compared by a CTest. These
  are float and compiler-specific by nature, so they are per platform and are
  *retired* at the end of stage D.
- **S2. `mow_sim` skeleton.** New `sim/` project containing only new code:
  `Fixed`, trig tables, integer sqrt, PCG32, byte writer/reader, FNV-1a 64 and
  SHA-256 (the existing `sha256.hpp` is dependency free), tick constants.
  Unit and property tests (identities, saturation, rounding, table checks).
  The three enforcement layers from section 2, with the allowlist initially
  empty because no legacy code is in `sim/` yet.
- **S3. CMake hygiene.** Remove the global `include_directories`, give every
  target its own includes, make `rts_simulation` a composite of object
  libraries. No source moves. Proves nothing leaks.

### Stage B: structure (gameplay bit-identical; legacy golden must match exactly)

- **S4. Delete dead code.** `src/gdextension/`, `test_dl*.cpp`, and the dummy
  `src/render/` with `Simulation::renderer_` and the `render_*` bridge methods
  (two benchmarks and one test touch them and are adjusted). glm is dropped.
- **S5. Network out of the simulation.** `Simulation` stops owning
  `NetworkManager`. It gains `step(const std::vector<InputCommand>&)`, which
  runs exactly one tick. The legacy `update(float delta_ms)` becomes a small
  wrapper outside `Simulation` (accumulator, speed scale, catch-up cap) that
  gathers commands and calls `step`. `InputCommand` and its codec move to
  `mow_sim`. `NetworkManager`, TCP and discovery move to `net/`.
- **S6. Replay out of the simulation.** The simulation exposes a command-log
  hook; the replay file writer and reader move to `tools/` and `net/`. The
  clock reads in `simulation.cpp` go (tick timing is measured by the caller).
- **S7. Content out of the simulation.** Loaders for unit stats, research,
  doctrines, roads, off-road, maps, mods and scenarios move to `mow_content`
  and hand the simulation a populated `ContentBundle`. No file, environment or
  console access remains in the rules code. Still `float` at this point.
- **S8. New ECS storage.** Introduce `World` (section 3) behind the existing
  `ComponentManager` interface and swap the storage. This is the **one
  structural step that can legitimately change results**, because today's
  `entities_with<>()` iterates an `unordered_map` and the new order is ascending
  ID. A diff in the legacy golden here means the old behavior depended on hash
  order, which is exactly the latent desync we are hunting. Each difference is
  investigated and shown to you, not silently re-recorded. Benchmarks recorded
  before and after.
- **S9. Hidden state becomes component or world state, one manager at a time.**
  Production and economy, then combat, logistics, AI, movement orders and
  patrol, spatial grid (derived data, rebuilt, excluded from hash and tested
  with the cache cleared), pathfinding caches (pure memoization, same test).
  After each, the full-state serializer and hash cover the new state in the same
  commit.
- **S10. One explicit schedule.** Split `Simulation::update` into systems in
  `sim/*/…_system.cpp`, listed in `schedule.cpp` in today's exact order
  (receive and apply commands, prediction, combat, environment, logistics,
  economy, AI, match record). `Simulation` shrinks to a thin facade.
- **S11. Physically move code into `sim/`.** One `git mv` commit per module
  (spatial, pathfinding, combat, logistics, production to economy, ai,
  simulation). The purity check becomes enforcing; every legacy `float`,
  `<cmath>`, `unordered_` and similar is an allowlist line with its count, its
  reason ("legacy float, removed in S23") and a removal stage. From here
  `mow_sim` cannot see Godot even by accident.

### Stage C: commands complete, first real determinism tests

- **S12. No world change except by command.** Classify all 121 bridge methods
  as command, query, or one-time setup. Mid-match actions that bypass commands
  today (`queue_faction_structure`, `queue_faction_unit`, `queue_road`,
  `destroy_resource_site`, `set_game_speed`, and the others in audit row 13)
  become command types with deterministic validation and rejection. Scenario
  set-up (unit spawns, depots, public roads) becomes part of the initial world
  built from content, not live calls. The engineer's "get within 4 m, then
  place" rule in `main.gd` becomes a "move then build" order inside the
  simulation. The GDScript road and settlement generator moves to
  `mow_content` using PCG32 and the same seeds' intent (layout may legitimately
  differ; shown to you). A test asserts every bridge method is classified.
- **S13. Whole-state hash, save, load, replay, headless runner.** Field-by-field
  serialization in fixed byte order of every component and world resource; a
  64-bit state hash per tick; versioned save and replay formats (old files
  rejected, not guessed at); `tools/mow_runner` (N ticks from a seed and a
  command list, no Godot); tests for determinism (same seed and commands twice,
  hashes equal every tick), replay (record then replay, identical end state)
  and round trip (save at tick T, load, continue, hash equals the uninterrupted
  run). These pass on a single compiler at this point, with float arithmetic.
  They are the net under stage D.

### Stage E1: the Godot edge (before the long arithmetic stage)

- **S14. Bridge rewrite.** `bridge/` exposes a small class: `submit_command`,
  `advance(real_seconds)` with the accumulator and a cap on ticks per frame,
  and double-buffered **packed snapshots** (`PackedFloat32Array` positions and
  headings, `PackedInt32Array` ids, types, states, health, factions) plus
  event buffers (combat, radio) read after each advance. `main.gd` moves to the
  snapshot, interpolates between the last two snapshots with the tick fraction,
  and drops per-unit calls. Legacy method names are kept as adapters until the
  last GDScript caller is migrated, then removed. `tools/validate.py` scenarios
  keep passing at every commit.

### Stage D: arithmetic, float to fixed-point (values change; your sign-off per slice)

This is the long pole: 1,925 lines mention `float` or `double`, 57 `hypot`,
33 `sin` or `cos`, plus rounding calls. Each slice is one module, converted
together with its tests, in dependency order:

- **S15** geometry, terrain, spatial grid, road and off-road tables.
- **S16** pathfinding and flow fields.
- **S17** movement and steering, patrol and orders.
- **S18** combat, projectiles, weapons, altitude bands.
- **S19** vision, fog of war, intel.
- **S20** logistics, fuel, aircraft, recovery.
- **S21** economy, production, research, requisition.
- **S22** territorial control, power grid, ports, control points.
- **S23a** AI.
- **S23b** time becomes ticks everywhere; `update(50.0f)` style deltas
  disappear. (Split from S23 once sized.)
- **S24** move amounts to `mow::sim::Amount` first (S24a), then positions and
  the rest to `Fixed` (S24b), each compared on its own. S24b was sized at about
  1,700 `float` uses in 66 files, too large for one change, and is split:
  1. remove unused old code;
  2. write the remaining `float` uses as `Coord` (the same type, so the golden
     must not change);
  3. switch `Coord` to `Fixed` one area at a time (territory, ports, power and
     control points; supplies, production and roads; combat; AI and unit data;
     positions and movement last), each compared with the build before it;
  4. during the territory area, settle the two progress bars that finish a tick
     late (a forward operating base, and one unit capturing a control point),
     asking before either changes;
  5. remove the last allowlist float entries (the old network code's can wait for
     S26), enable `-Wfloat-equal`, and retire the per-platform legacy goldens.

For each slice you get a short table: behavior before, behavior after, and the
difference (winner, final tick, unit counts, resource totals, balance gate
result). Only after you approve does the new golden replace the old.

### Stage E2: data, hash agreement, networking, CI

- **S25. Balance into data.** The constants in audit row 16, plus AI thresholds
  and the GDScript starting resources, move to `data/` files read by
  `mow_content`. `mow_content` computes a **content hash** over the canonical
  loaded definitions; it replaces the map hash in the handshake and is checked
  by a test that changing any number in `data/` changes the hash.
- **S26. `mow_net`.** Lockstep adapter: command batches with an input delay,
  periodic state-hash exchange, a desync report that names the tick. The
  existing TCP and UDP code is reused behind a small `Transport` interface;
  whether the transport is that, ENet or WebRTC is open question 5.
- **S27. Cross-platform golden and CI.** `tests/golden/scripted_match.hashes`
  checked in, verified on at least MSVC and GCC (and Clang if you want it), plus
  ASan and UBSan jobs for the `mow_sim` target and its tests. This is the first
  moment the cross-compiler claim is meaningful, because it needs stage D done.
- **S28. Documentation.** `docs/architecture/README.md`, `docs/glossary.md`
  (Economy, Combat, Pathfinding, FogOfWar, Production, AI, Logistics,
  Territory, with the code names that map to each), and `CLAUDE.md` updated to
  match the code as it actually is.

Deliverables to steps: 1 layers (S11, S14), 2 command pipeline (S12), 3 tick
entry (S5), 4 headless runner (S13), 5 determinism test (S13), 6 golden hash
(S27), 7 replay test (S13), 8 round trip (S13), 9 enforcement (S2, S11),
10 balance in data (S25), 11 CI and sanitizers (S27).

## 6. Proving "gameplay did not change"

- **Stages B and C:** the recorded per-tick checksums and summaries must be
  **identical** after each step, on the same compiler. Any difference stops the
  work and is reported.
- **Stage D:** values legitimately move. The test becomes behavioral: same
  winner, same final tick within a stated window, unit and resource totals
  within a stated percentage, and `faction_balance` still passing. Proposed
  starting tolerance, to be agreed (open question 6): winner identical, final
  tick within 2 percent, totals within 1 percent. Anything outside is shown to
  you rather than re-recorded.
- **Always:** `tools/validate.py` Godot scenarios pass, and you can play it.

## 7. Risks

1. **Float to fixed is large and changes balance.** The `faction_balance`
   equal-budget matchups could flip. Mitigation: module-sized slices, tolerance
   tests, your sign-off, and doing it last so everything else is already tested.
2. **Order-dependent behavior surfaces in S8.** Some current results likely
   depend on unordered-map order. Fixing them is the point, but it will change
   outcomes that look "right" today.
3. **The uncommitted infantry work** touches `factions.*`, `ai_manager.cpp`,
   `combat_manager.cpp`, `CMakeLists.txt` and unit data. It must land (or be
   parked on a branch) before S4, or every step will conflict with it.
4. **`Simulation` is a god object** with well over a hundred public members used
   by the bridge, the AI and about 30 test files. Slicing it will touch tests
   heavily. Tests are updated with each slice, never loosened.
5. **Hidden manager state** (S9) is where hash coverage is easiest to get wrong.
   The "every world resource has a serializer" test and a mutation test (change
   a field, expect the hash to change) are the guard.
6. **The AI** reads the simulation through direct accessors (production
   manager, component manager, vision). It must end up reading a read-only view
   and acting only through commands, with no more information than a player has.
7. **Performance.** A bitset ECS and 64-bit math can regress hot loops.
   `rts_scale_benchmark` runs before and after S8 and each stage D slice;
   numbers recorded in `docs/PERFORMANCE.md`.
8. **Second compiler locally.** The development machine has MSVC only (no g++
   or clang on the path). Docker is installed, so GCC and Clang runs can be done
   in a container; otherwise they run in CI only.
9. **Save and replay compatibility.** Existing replay files stop loading.
   Policy: bump the version and reject old files with a clear message.
10. **Godot 4.7.2 and godot-cpp pinned commit** are new; bridge work (S14) may
    hit API surprises. Contained to `bridge/`.
11. **Command coordinate range.** Today's `int16` position encoding with a
    per-world scale caps resolution on large maps; not verified for 26 km
    scenarios. Replaced by `Fixed` raw values in the new command codec (S12).
12. **Scope.** This is a multi-week effort. Each step is small, but there are
    about 28 of them, and S15 to S23 are the slow ones.

## 8. Open questions (your decisions)

1. **Fixed-point format.** Q47.16 in `int64` (recommended), or `int32` Q16.16
   (half the memory, but squared distances and position differences need
   separate wide handling and a world is capped near plus or minus 32 km)?
2. **ECS.** In-repo minimal ECS (recommended) or EnTT behind a stable-order
   wrapper?
3. **Order of work.** Structure first with an allowlist ratchet and arithmetic
   last (recommended), or convert each module to fixed-point as it moves?
   The second gives cleaner `sim/` content early but changes values in every
   step, so you cannot tell structure bugs from arithmetic drift.
4. **Infantry WIP.** Commit it to a branch (or merge) before S4? Which?
5. **Transport for `mow_net`.** Keep the existing TCP and UDP stack, or use
   Godot ENet or WebRTC? "Peer to peer with no servers" needs either NAT
   traversal (WebRTC with a signalling and STUN service) or players forwarding
   ports. Not needed before S26, so it can wait.
6. **Tolerances** for approving stage D changes (proposal in section 6).
7. **Tick rate.** 20 ticks per second is hard-coded today (50 ms). Keep it as a
   single constant in `mow_sim`, changeable only with a golden update.
8. **Cleanup scope.** OK to delete `src/gdextension/`, `src/render/`, the
   `test_dl*.cpp` files and the Linux-only `rts_benchmark` (which depends on the
   dummy renderer)?
9. **Branching.** One long-lived branch, `arch-ecs-restructure` (now), with one
   commit per step and a PR per stage, or a PR per step?

## Findings recorded during Stage B

- **Godot contracts (2026-11-25, after S7):** `python tools/validate.py contracts` passes except `build_menu_hover`, which fails 21 checks, all for the nine infantry units: `godot/project/ui/build_descriptions.json` has no entry for any rifle company, brigade or division, and the unit data has no description. This comes from the infantry commit (`2a20c20`), not from the migration. `presentation_pacing` failed once while a compile ran in parallel and passed alone.
- **Build-order pitfall:** restoring a file by copying keeps the copy's old timestamp, so ninja can keep objects built against a different version of a header. After swapping a header for a comparison, touch it and rebuild everything before trusting results.

- **Fire order depends on the standard library (found in S9f; RESOLVED in S9g, approved and applied: see that row).** `SpatialGrid::query_all()` walks an `unordered_map` of cells, and `CombatManager::resolve_fire` fires units in that order. The order is whatever MSVC's hash gives; libstdc++ gives another. I tried making it ascending entity id (a one-line sort) and compared: **three of the four legacy scenarios change** (`ai_match` from checkpoint 100, `logistics` from 300, `scripted_assault` from 200; `bare_battle` is unchanged). Same final tick, entity count and result, different digests: shots are fired and projectiles spawned in a different order, so who lands the killing blow differs. This is exactly the latent desync the migration is meant to find: two machines with different standard libraries would not agree. I reverted the change so the golden stays exact, and recorded the sorted result outside the repo. **Proposed:** a separate commit "canonical fire order" that sorts `query_all()` (and, if the golden shows it matters, the in-cell order of `query_in_region`) and re-records the golden with this explanation. It is a rule change by the strict reading of CLAUDE.md, so it waits for your yes.
- **In-cell order of the spatial index was history, not state (RESOLVED in S9g: queries now return ascending ids).** Entities in a cell are kept in the order they arrived, and `query_in_region` (projectile impacts, nearest-enemy search) returns them in that order. A match restored from a save would rebuild cells in id order and could then disagree with the match that never stopped. The full-state hash includes the in-cell order so any such difference is visible; making queries order-independent belongs with the canonical-fire-order change above.
- **Two logistics caches are not pure memoization.** `safe_return_cache_` reuses an estimate while an aircraft stays within 25 m of where it was computed, so a cold cache can answer differently from a warm one. They are written as state for now. Removing the cache or making it exact is a Stage D decision; the pathfinding flow-field cache, by contrast, is a pure function of the grid and is excluded (and a test shows prewarming it does not change the bytes).
- **Readers are deferred. (RESOLVED in S13a to S13c.)** Every piece of the whole state now has a writer and a bounds-checked reader, component data included, and the round trip is tested. It found three things the writer had called "rebuilt" that were state (vision sources, the contact grid, radar contacts); see S13b.
