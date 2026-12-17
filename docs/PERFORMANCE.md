# Native intel detection evidence — 2026-11-08

Release build, macOS arm64, Apple M1 Pro (10 physical cores), 32 GiB RAM.
Commands, run sequentially after `cmake --build build --parallel 8`:

```sh
./build/rts_intel_benchmark 0
./build/rts_intel_benchmark 1
```

The isolated workload has 1,000 authored ground units (500 per side), all moving
on parallel routes, 100 fixed 50 ms ticks, vision enabled and AI disabled. Enemies
are beyond visual/weapon range but inside some intel coverage. Mode 0 disables
only intel range; mode 1 retains authored ranges. Assertions require at least
900 units moving and contacts present only with intel enabled. All 1,000 moved.

| Intel | Average native tick | P95 | Maximum | Contacts observed |
|---|---:|---:|---:|---|
| Off | 1.171 ms | 1.787 ms | 2.223 ms | No |
| On | 1.515 ms | 3.013 ms | 3.724 ms | Yes |

Both runs ended with hash `16625136552621004743`: radar alone did not turn this
non-engagement into a fight. This is one comparative run, not a scaling envelope.
Timing includes native simulation/vision/intel work, not Godot rendering. It
makes no FPS claim and does not measure the cost of rendering range envelopes.
Benchmark source: `benchmark/intel_benchmark.cpp`.


## Slice 4 engine allocator microbenchmark — 2026-11-09

Apple M1 Pro, 10 physical cores, 32 GiB RAM, macOS arm64; Release native library,
Godot 4.7.2 headless/Dummy audio. Command:

```
python3 tools/validate.py slice4_audio --timeout 45
```

The assertion-backed fixture separately exercises real native moving units and
an airborne paid paradrop transport. Its allocation timing feeds 1,000 already
computed audible candidates into `engine_audio.apply_candidates` for 20 passes.
It asserts exactly eight persistent voice nodes, selection of the nearest units,
stable ownership and cleanup at match end. Final full-sweep mean allocation time:
1.863 ms per call (eight voices). Source selection runs at most 10 Hz in game.

This is only a nearest-voice allocation microbenchmark. It excludes native
simulation, snapshot/pose collection, rendering, full audio mixing and a moving
1,000-unit rendered workload. It is not a game FPS or whole audio-frame budget
claim. The 23.50-second audio reel separately verifies non-silent segments and
no PCM clipping, not CPU scaling or subjective sound quality.


## Crowded combat and single-player snapshot follow-up — 2026-11-09

Apple M1 Pro, macOS arm64, 10 physical cores, 32 GiB RAM; Release build from
`cmake --build build --parallel 8`. Native commands:

```
./build/rts_combat_benchmark 2000 100
python3 tools/validate.py combat_benchmark_2000 --timeout 60
./build/rts_skirmish_benchmark
```

The combat fixture starts 2,000 units per faction in a dense active fight and
samples 100 fixed 50 ms ticks. It asserts combat, projectiles, destruction and
a native average below 12 ms. Before this follow-up, with ground separation
restored but no crowd bound or event-audience cache, the average was 33.197 ms
and p95 was 74.903 ms. After gating automatic network snapshots to multiplayer,
checking event ownership first, caching combat observers without fog and bounding
crowded-cell separation work to 64 candidates per body, the final validation
reports 9.001 ms average, 8.711 ms p50, 15.010 ms p95 and 25.172 ms maximum.
Its 4,000 initial units yielded 3,497 survivors and 6,270 fired projectiles;
initial/final state hashes were `4565373831983786770` and
`11650110860465471671`. The output is in
`validation/artifacts/combat_benchmark_2000/20261110T025226.717970Z/`.

The separate 1,000-unit, 400-tick active skirmish fixture includes movement,
180 projectile-active ticks, 544 destroyed units and one production build. It
reported 0.617 ms average, 1.856 ms p95 and 7.303 ms maximum. The workloads
are isolated native timing, not a Godot rendering, FPS or full-match pacing
claim. The combat fixture has no fog; the skirmish fixture is smaller and is
not a 4,000-unit rendered proxy. Human play still needs to assess frame pacing
when enemies appear and the effect materials first warm up.

### Crowded vehicles drive aside — 2026-11-10

Same machine and build. Ground-unit separation was reworked so an overlapped
stopped vehicle drives to a free spot and back instead of being slid (see
"Ground-unit separation" in STATUS.md). That adds a search for free spots, so
the cost was measured against the push-only version above.

- `combat_benchmark_2000` (4,000 tanks packed into two 20 m squares, the worst
  case for this: every tick thousands of overlapped stopped units): 10.6 ms
  average, 17.2 ms p95, 37.6 ms maximum, against the 12 ms gate. The push-only
  version was 6.3 ms. It passes with about 1.4 ms to spare, and runs were taken
  while other sessions used the machine, so treat it as marginal.
- `rts_skirmish_benchmark 1950 400`: 4.0 ms average, 12.5 ms p95, 20.7 ms
  maximum, against 2.8 ms push-only.
- `rts_scale_benchmark 1000 100 100`: 0.39 ms average, unchanged.

A first version of the search scanned every reserved spot linearly for every
candidate and averaged 17 ms on the skirmish fixture; reserving spots in the same
kind of grid as the hulls, one request per unit, no trigonometry per candidate and
an 8-tick backoff for packed crowds brought it to the numbers above. These are
isolated native timings, not a rendered frame-rate claim.

## Radio callouts (2026-11-10, Apple M1 Pro, Release)

Simulation and presentation measured separately; neither is a frame-rate claim.

- Simulation: `./build/rts_skirmish_benchmark 1950 400` (3,951 units) averages
  4.00 ms per tick (p95 12.8, max 20.5), unchanged from the 4.0 ms recorded
  before radio reports. The air check runs on the vision refresh over aircraft
  only; depot reports are raised only where a capture completes. A native test
  holds 1,500 hostile aircraft in sight for 200 ticks and gets one report.
- Presentation (headless Godot, GDScript): the announcer takes 7.9 ms to accept
  one packet of 2,000 synthetic reports and ends with at most six queued. The
  bridge can deliver at most 64 per side, so a real packet costs about 0.25 ms.
  An idle or speaking announcer costs about 2 microseconds a frame.

# ECS component storage: hash maps to paged arrays (migration step S8) — 2026-11-25

Release build, Windows x86_64, MSVC 19.44. `rts_scale_benchmark <units> 100 100`
(movement and formation, 100 fixed 50 ms ticks, cache-hit ticks). Three runs
each, built from the commit before S8 and from S8. Not a rendering or FPS claim.

| Units | Before (avg tick ms, 3 runs) | After (avg tick ms, 3 runs) |
|---|---|---|
| 1,000 | 0.260, 0.256, 0.267 | 0.261, 0.247, 0.241 |
| 5,000 | 1.604, 1.631, 1.628 | 1.316, 1.330, 1.227 |

Final state hash is identical before and after at both sizes (1,000 units:
18010480966586210294, 5,000 units: 8030476276115019090), so the new storage and
its ascending-id iteration changed no result in this workload. Run-to-run noise
on this machine is about 5 percent.

## S9g: canonical fire order (2026-11-25)

`SpatialGrid::query_all()` and `query_in_region()` now return ascending entity ids. They used to follow the standard library's hash order over the cell map (and arrival order inside a cell), which is why fire order differed between compilers. `rts_combat_benchmark 2000 100`, Release, MSVC 19.44, three runs each: average tick 6.70, 6.70, 6.77 ms before; 7.19, 7.22, 7.36 ms after (about +7%, p50 5.7 to 6.5 ms). Sorting `query_in_region` on top of `query_all` made no measurable difference. The benchmark's final state hash changed with the order, as expected.

# A whole-match benchmark, and link-time optimization (2026-12-07)

Release build, Linux x86_64 in a 4-core cloud container, GCC 13.3. Native time
only: no Godot, no rendering, no frame-rate claim. This machine is slower than
the Ryzen and M1 machines above, so compare the numbers with each other, not
with earlier sections.

## The match benchmark

`./build/rts_match_benchmark [ticks] [seed]` (`benchmark/match_benchmark.cpp`)
plays the shipped 40 km Broken Strait map with fog of war on, the scenario's AI
against a second AI on the player's side (as the scripted golden's AI-against-AI
match does), both building, ordering forces and fighting. It runs up to 24,000
ticks (20 minutes) and stops when a side wins. It fails if nothing was built or
nobody fought. It times two things:

- **tick**: one simulation step plus the player-side AI.
- **sync**: `Simulation::full_state_hash()`, which a network match takes every
  20 ticks to check that both computers agree. Timed on those ticks only, and
  not part of "tick".

Seed 1 ends at tick 10,845 (about 9 minutes) with the enemy winning. It starts
with 4 units and peaks at 163, with 5 constructions. Three runs:

| | avg | p50 | p95 | p99 | max |
|---|---:|---:|---:|---:|---:|
| tick (ms) | 0.32 to 0.33 | 0.21 | 1.05 | 1.39 | 9.9 to 12.6 |
| sync (ms) | 12.1 to 12.2 | 12.1 | 14.0 | 14.6 to 16.1 | 17.7 to 19.8 |

Final state hash `27b7513d579041f8` every run.

What this says: a match the AI plays today stays small (163 units at most), and
its ticks cost a third of a millisecond. The network state check, taken once a
second, costs about 37 times an average tick, more than any single tick but the
rare spike. That is the check performance plan item 3 targets. Big crowds are
still measured by the skirmish, combat and scale benchmarks, which this one does
not replace.

## Link-time optimization

The root `CMakeLists.txt` now turns on link-time optimization
(`CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE` and `_RELWITHDEBINFO`) for the
simulation, its tests and benchmarks and the Godot bridge, when the compiler
supports it. godot-cpp and sanitizer builds are left without it.
`-DMOW_LTO=OFF` turns it off. Debug builds are unchanged.

Three runs each, without (`-DMOW_LTO=OFF`) and with, alternating:

| Benchmark | Without | With | Change |
|---|---|---|---|
| Match tick, `rts_match_benchmark` (avg ms) | 0.322, 0.332, 0.332 | 0.324, 0.322, 0.328 | none |
| Match sync check (avg ms) | 12.14, 12.20, 12.23 | 13.12, 13.11, 13.40 | about 8% slower |
| Skirmish, `rts_skirmish_benchmark 975 400` (avg ms) | 4.63, 4.80, 4.83 | 4.73, 4.67, 4.54 | about 2% faster |
| Packed fight, `rts_combat_benchmark 2000 100` (avg ms) | 14.71, 13.79, 13.97 | 13.63, 13.50, 13.35 | about 4% faster |
| Scale, `rts_scale_benchmark`, cached tick (avg ms) | 0.90, 0.90, 0.91 | 0.79, 0.78, 0.86 | about 10% faster |
| Scale, building one set of route maps (ms) | 1044, 918, 930 | 808, 813, 815 | about 12% faster |

Two more runs of the match benchmark with the optimized build first gave the
same sync result (12.6 and 12.2 ms with, 11.5 and 11.5 ms without), so the
slower state check is real and not the order of the runs. It writes the state
one byte at a time through small inline functions, and the optimizer lays that
loop out differently. Plan item 3 replaces that loop with bulk writes.

Results are identical with and without: the match's final hash
(`27b7513d579041f8`), the packed fight's (`12257572012720056309`), the scale
run's (`1972809319179800460`) and the skirmish's survivors (962 of 2,001, after
261 ticks of shellfire). All 28 test suites pass in the optimized build,
including the scripted and skirmish goldens, which compare full state hashes
over whole matches. The packed fight's 12 ms
average check fails on this machine with and without.

Not checked here: the MSVC (Windows) build, which is the one the game ships
with. CI builds and tests it on Windows; its speed there was not measured.

# Per-unit frame cost outside the models (2026-12-07)

Apple M1 Pro, macOS, Godot 4.7.2, Release extension. Broken Strait with added
friendly ground vehicles that stand still. These are script times for the
presentation, not frame rates and not simulation scale. Before is `8b2a5df`.

With a window (1920x1080, Compatibility renderer), 200 added units, camera at
1,500 m:

| Per frame | Before (ms) | After (ms) |
|---|---:|---:|
| Unit icons, `strategic_icon_overlay.gd` `_draw` | 9.7 | 1.4 |
| `_sync_unit_transforms` | 8.1 | 1.3 |
| `_update_range_envelopes` | 1.9 | 1.0 |
| `_update_hover_context` | 1.4 | 0.5 |
| All of `main.gd` `_process` | 12.0 | 3.2 |

Headless, the same functions with more units:

| | 200 before | after | 800 before | after |
|---|---:|---:|---:|---:|
| `_sync_unit_transforms` (ms) | 6.5 | 1.0 | 26.0 | 4.9 |
| `_update_range_envelopes` (ms) | 1.8 | 1.0 | 7.5 | 4.4 |
| One merge of a dense group's 400 m circles (ms) | 78 | 24 | 1346 | 160 |

What cost the time and what changed:

- Each unit sampled the ground five times a frame, and each sample redid the
  coastline maths for four terrain vertices. Vertex heights are now kept, and a
  standing unit keeps its ground height and slope.
- Each unit icon was issued from script every frame. Each unit now has its own
  canvas item, redrawn when it changes and otherwise only moved. Draw calls are
  not reduced.
- Merging range circles compared every circle with every other. It now stops
  once a circle is covered; the outline is the same. A moving group of 800 can
  still stall a frame when its outline is rebuilt.

Icons drawn by the old and new overlay look the same side by side. They are not
pixel-identical: icon lift is rounded to 0.25 px and the end of an aircraft's
drop line to 0.5 px, which changed about 2% of pixels in a 1280x720 view of 120
overlapping icons (about 0.02% by more than a quarter of full brightness).

`test_unit_overlay_cost.gd` (`tools/validate unit_overlay_cost`) asserts that the
work is not repeated and that a unit out of sight loses its icon at once.

Not measured: rendered frame rate before and after (the display was asleep, and
`tools/battle_benchmark.gd` now stops when frames are not drawn), moving or
fighting crowds, icon cost while zooming, and Windows.

# Rendered crowds: merged model parts and zoom-tied shadows (2026-12-07)

Apple M1 Pro, macOS, Godot 4.7.2 Compatibility renderer, 1920x1080, Release
extension, vsync off. Rendered frame rate of the presentation, not simulation
scale. `tools/battle_benchmark.gd` starts Broken Strait and adds friendly ground
vehicles that stand still, so there is no combat or movement cost.

```bash
MANDATE_DEBUG_BRIDGE=1 RTS_BATTLE_UNITS=0,50,100,200,400,800 godot \
  --path godot/project --resolution 1920x1080 --script res://tools/battle_benchmark.gd
```

At 420 m camera distance:

| Added units | Draw calls before | after | fps before | after |
|---:|---:|---:|---:|---:|
| 0 | not run | 712 | not run | 28.7 |
| 50 | not run | 1,931 | not run | 24.7 |
| 100 | not run | 3,132 | not run | 21.5 |
| 200 | 19,522 | 5,534 | 9.6 | 16.1 |
| 400 | 37,108 | 10,234 | 5.8 | 10.8 |
| 800 | 71,757 | 19,726 | 3.4 | 6.7 |

Merging alone (shadows unchanged) gave 10,020 draws and 14.2 fps at 200 units.

Reading of the result:

- This machine does not reach 60 fps even with no added units, and cost rises
  steadily with the count. There is no knee that would justify a value for
  `prototype_visual_limit`, which is still read and never used.
- Models are not drawn at 1,500 m, yet 200 added units still run at 18 fps
  there. At that distance, with 200 added units, a frame took 51.7 ms; hiding
  the overlay and range-outline nodes gave 37.4 ms, and also stopping
  `main.gd`'s `_process` gave 25.5 ms. A limit on models would not remove that.
- Not measured: Windows (the shipping platform), combat, moving crowds.

## Windows, with a real GPU (2026-12-09)

Separate from the Apple M1 Pro numbers above; the two machines are not comparable.

- Adapter: NVIDIA GeForce RTX 4070 Ti SUPER, driver 610.88, Windows 11.
- Renderer: Godot 4.7.2 Compatibility (OpenGL 3.3), 1920x1080, vsync off.
- Build: MSVC (VS 18 Build Tools), Release, CMake with Ninja, `build/windows`.
- Workload: `tools/battle_benchmark.gd`, same command as above with
  `RTS_BATTLE_UNITS=0,50,100,200,400,800`. Standing friendly ground vehicles on
  Broken Strait, so no combat or movement.
- Baseline: commit `8b2a5df` (before the merged parts and zoom-tied shadows),
  with `battle_benchmark.gd` copied in. After: `9fc66b7`. Both builds are before
  the per-unit overlay work (`5762fb3`, section above); that is measured in the
  next subsection.
- Method: three runs of each, alternating baseline and after. Table values are the
  median of the three; the spread between runs was under 5% except where a range
  is given.

Frames per second and draw calls, baseline -> after, at two camera distances:

| Added units | fps at 420 m | draws at 420 m | fps at 1,500 m | draws at 1,500 m |
|---:|---:|---:|---:|---:|
| 0 | 236 -> 254 | 1,973 -> 712 | 232 -> 297 | 1,855 -> 642 |
| 50 | 87 -> 136 (136-141) | 6,597 -> 1,955 | 72 -> 102 | 1,855 -> 642 |
| 100 | 54 -> 90 (90-95) | 10,956 -> 3,228 | 41 -> 59 | 1,855 -> 642 |
| 200 | 29 -> 54 (53-55) | 19,624 -> 5,732 | 22 -> 29 | 1,855 -> 642 |
| 400 | 16 -> 28 | 37,324 -> 10,690 | 11 -> 14.5 | 1,855 -> 642 |
| 800 | 8.2 -> 14.6 (14.5-17.0) | 71,922 -> 19,930 | 5.7 -> 7.1 | 1,855 -> 642 |

`tools/gpu_benchmark.ps1` (the default skirmish, no added units) showed no
regression. Average frame time before -> after: close 4.37 -> 4.07 ms, default
4.15 -> 3.86, wide 4.33 -> 3.16, strategic 5.52 -> 3.21. Draw calls 1,853 -> 576
in the close view. GPU time per frame was 2 to 3 ms in both.

Reading of the result:

- The merge is a gain on this GPU as well: 1.1x to 1.9x in frame rate, and draw
  calls fall 2.8x (no added units) to 3.7x (800 added units).
- With added units the frame is CPU bound, not GPU bound. At 200 units and 420 m
  the frame takes 18.7 ms, of which the renderer's CPU work is 4.3 ms; the
  benchmark's script time (`process_ms`) is about the whole frame. Cost grows by
  about 0.074 ms per added unit at 420 m.
- At 1,500 m models are not drawn (642 draw calls whatever the count), yet 800
  added units still take 144 ms a frame (7 fps). That is per-unit script cost,
  and a smaller draw count cannot remove it.
- A 60 fps frame (16.7 ms) fits about 160 added units at 420 m; 200 gives 54 fps.

On `prototype_visual_limit` (`main.gd` line 283, set from
`RTS_PROTOTYPE_VISUAL_LIMIT`, never used): the data does not argue for deleting
it. The default of 200 sits where this GPU drops under 60 fps, and the 1,500 m
result shows that the cost that remains scales with the number of model wrappers,
which is what a limit would cap. It only helps if units beyond the limit skip
the wrapper and are drawn by the batched MultiMesh, so wiring it up is a
presentation change to decide on, and the value should be measured again with the per-unit script cost work, which moved the knee: see
the next subsection, which supersedes this paragraph's numbers.

Not measured: combat, moving crowds, other adapters or renderers
(Forward+ and Mobile were not run), and 60 fps targets on lower-end GPUs.

### With the per-unit overlay work (2026-12-09)

Same machine, build and workload as above. Baseline `9fc66b7`, after `059a5ac`
(`main` with `5762fb3`, "Cut per-unit frame cost outside the models"). Three
runs each, alternating, medians, and the same newer `battle_benchmark.gd` on both
sides. ctest (28 of 28) and `validate.py contracts` (49 scenarios, 0 failures,
including `UNIT_OVERLAY_COST` and `RANGE_ENVELOPES`) pass on `059a5ac`.

Frames per second, baseline -> after (range of the three runs after):

| Added units | 420 m | 1,500 m |
|---:|---:|---:|
| 0 | 255 -> 251 | 300 -> 295 |
| 50 | 146 -> 195 (185-219) | 106 -> 186 (184-198) |
| 100 | 93 -> 143 (140-172) | 58 -> 125 (122-134) |
| 200 | 55 -> 94 (90-99) | 29 -> 72 (57-73) |
| 400 | 30 -> 47 (44-47) | 15 -> 37 (33-38) |
| 800 | 16 -> 25 (24-31) | 7.3 -> 19 (19-20) |

Draw calls are unchanged (this work is script cost, not drawing). With no added
units the two builds are the same within noise, as they should be.

- At 1,500 m, where no models are drawn, the gain is 1.8x to 2.6x. The
  benchmark's script time with 800 added units falls from 142 ms to 58 ms.
- At 420 m the cost per added unit is now about 0.03 to 0.045 ms (it was about
  0.07). A 60 fps frame fits about 300 added units; 200 units run at 94 fps.
- The runs after the change vary more than the baseline (for example 200 units
  at 1,500 m: 57 to 73 fps), so read single figures to within about 10%.
- A few single frames take hundreds of milliseconds right after a unit group is
  added (for example `process_ms` 549 at 50 units, 120 m); the frame-rate
  medians are not affected.

`prototype_visual_limit` (`main.gd`, still read and never used): with the
overlay work in, the crowd sizes where this GPU drops under 60 fps moved from
about 160 to about 300 added units, and 800 units still give 25 fps. The default
of 200 is now well under the knee, so nothing here needs it wired up to keep a
normal skirmish smooth. If it is wired up later it should cap model wrappers
with a MultiMesh fallback, not units, and a value near 300 would match the
data. Deleting it is also reasonable; it costs nothing while unused.

Not measured: combat, moving crowds, other adapters or renderers.

# Native benchmarks with the Windows compiler (2026-12-13)

Commit `0a6c7e2`, Windows 11, MSVC 19.51, Release with link-time optimization,
`tools/build_windows.ps1 -Test` (28 of 28 CTests passed). Native time only. Each
benchmark was run three times from the repository root; the figures are the range
of the three averages. There is no MSVC build without the optimization or from
before the crowding work to compare with, so this shows no gain or loss, only
where the shipped build stands.

| Benchmark | Average ms |
|---|---|
| Match tick, `rts_match_benchmark` | 0.226 to 0.229 |
| Match sync check, same run | 10.9 to 11.0 (p99 12.8 to 14.5) |
| Packed fight, `rts_combat_benchmark 2000 100` | 10.1 to 10.6 (p95 25.0 to 25.6, passes the 12 ms check) |
| Skirmish, `rts_skirmish_benchmark 1950 400` | 6.5 (p95 15.5 to 16.1) |
| Scale, `rts_scale_benchmark 5000 100 100` | 2.5 |

The match and packed-fight final hashes (`27b7513d579041f8`,
`12257572012720056309`) are the same as the GCC ones above. The network state
check in this table writes and hashes one byte at a time; the next section
replaces that.

## A faster network state check (2026-12-13)

Plan item 3. Same machine and build as above. Timing added for the measurement
only showed `full_state_hash()` in the match benchmark building about 6 MB of
state late in the match (spatial index and movement grids 2.5 MB, sight 1.9 MB,
terrain and infrastructure 0.9 MB, the command log 0.6 MB): about 6.5 ms to
write it and 4 ms to hash it.

| Match sync check, `rts_match_benchmark`, three runs | avg ms | p99 ms |
|---|---|---|
| Before | 10.9 to 11.0 | 12.8 to 14.5 |
| After | 2.96 to 2.97 | 4.43 to 4.46 |

Every hash is the same as before: all goldens pass unchanged and the save format
is the same.

- `ByteWriter` stores a whole value at once, and large grids in one call.
- `Fnv1a64::bytes` multiplies once for a run of zero bytes. FNV-1a only
  multiplies on a zero byte, so the result is unchanged, and most of a match's
  state is zeros.
- `full_state_hash()` keeps its buffer between calls.

The tick time is unchanged (0.22 ms). The check still grows with the map's grids
and with the command log, which only gets longer as a match goes on. Not
measured: GCC or Clang, and a real two-machine match.

## The freeze when a unit type first appears (2026-12-13)

Windows, RTX 4070 Ti SUPER, Compatibility renderer, 1920x1080, vsync off. A
probe started Broken Strait and added one unit of each type, twice, taking the
worst frame of the next 20 for each.

| | Before | After |
|---|---|---|
| Worst frame, first MBT / artillery / anti-air | 89 / 264 / 366 ms | under 20 / under 20 / 31 ms |
| Worst frame, first VTOL | 200 ms | under 20 ms |
| Second unit of a type | 4-9 ms | 4-9 ms |
| Match loading | 11.5 s | 13.1 s |

The cost was reading each model from disk on the frame its first unit appeared
(up to 297 ms for one model). Every unit model is now read as the match starts.
Video memory after loading rose from 1,407 to 1,848 MB.

Reading them on background threads kept loading at 11.5 s, and was rejected:
the headless renderer reported errors such as "Initializing already
initialized RID" in six contract scenarios.

Not measured: a slower disk, a smaller GPU, or the macOS machine where the
freeze was first seen.

## Crowds that move and fight (2026-12-13)

Windows, RTX 4070 Ti SUPER, Compatibility renderer, 1920x1080, vsync off,
camera at 420 m. `tools/combat_benchmark.gd` puts blocks of units on open
ground away from both bases and measures 300 frames standing, moving, and
fighting an equal enemy block. One run each.

| Units drawn | Phase | fps | p95 frame | Game loop | Renderer CPU |
|---:|---|---:|---:|---:|---:|
| 100 | standing | 197 | 6.1 ms | 1.2 ms | 2.5 ms |
| 100 | moving | 172 | 7.8 ms | 1.9 ms | 2.5 ms |
| 200 | standing | 139 | 8.7 ms | 2.3 ms | 3.5 ms |
| 200 | moving | 110 | 15.0 ms | 4.1 ms | 3.5 ms |
| 200 | fighting (100 a side) | 123 | 9.8 ms | 2.5 ms | 4.2 ms |
| 400 | standing | 84 | 14.7 ms | 4.8 ms | 5.5 ms |
| 400 | moving | 54 | 34.0 ms | 10.9 ms | 5.6 ms |
| 400 | fighting (200 a side) | 64 | 19.7 ms | 6.1 ms | 7.1 ms |
| 800 | fighting (400 a side) | 37 | 32.8 ms | 13.2 ms | 10.5 ms |

The game loop is `main.gd` `_process`. Its largest parts in the two worst rows:

| Part (ms a frame) | 400 moving | 800 fighting |
|---|---:|---:|
| `_sync_unit_transforms` | 4.1 | 6.9 |
| `_update_range_envelopes` | 5.1 | 2.8 |
| Hover context and magnifier | 0.9 | 1.6 |
| Simulation (bridge `advance`) | 0.3 | 0.8 |

- The simulation is under 1 ms of a frame on average. The cost is presentation.
- Little fighting happens in 300 frames at these frame rates (47 of 800 units
  died), so this measures the start of an engagement.
- One move order takes at most 256 units (`MAX_COMMANDS_PER_TICK`) and is
  refused whole above that. The game sends the selection in one order, so a
  move for more than 256 selected units does nothing.

Not measured: other camera distances, other GPUs, aircraft or ships.

### Per-unit script work (2026-12-13)

The slope under a moving unit is now reused until it has moved 2 m, and two
per-type catalog answers are kept. Same benchmark, one run each:

| `_sync_unit_transforms` (ms a frame) | Before | After |
|---|---:|---:|
| 200 moving | 1.8 | 1.0 |
| 400 moving | 4.1 | 2.6 |
| 800 fighting | 6.9 | 4.9 |

Frame rate with 800 fighting went from 37 to 43 fps, and with 400 moving from
54 to 61. Runs vary: 200 standing read 113 fps here and 139 before, although
nothing changed for standing units beyond the two kept answers.

### Range outline merge in C++ (2026-12-13)

For 400 units, merging one outline took 15 to 22 ms in script, at most one
outline every 100 ms: a stall of that length each time. The merge is now
`src/bridge/range_outline.hpp` (presentation only) and takes under 1 ms; a
whole rebuild, draped on the ground, takes 1 to 2 ms.

| 400 moving | Before | After |
|---|---:|---:|
| `_update_range_envelopes`, average | 5.1 ms | 2.1 ms |
| p95 frame | 34.0 ms | 15.5 ms |
| fps | 54 | 76 |

"Before" also lacks the per-unit change above; with only that, fps was 61.
What is left of the cost is gathering the circles in script every frame
(1.4 ms for 400 units).

### Long frames when units arrive (2026-12-13)

Building a unit's view takes about 1 ms, and every unit that arrived was built
in the same frame. The game now builds at most 8 a frame; the rest follow, so
a large batch (a loaded match, a big landing) fills in over several frames.

A probe added 200 units at once to a running match: the longest frame went from
220-300 ms to 90 ms, and that frame also holds the probe's own 200 creation
calls. Adding 200 more gave no frame over 40 ms.

Separate from this and still open: with 800 units at 1500 m every frame takes
about 53 ms, of which the game's script loop is about 14 ms.

## Separation in a packed fight (2026-12-13)

`rts_combat_benchmark 2000 200` (4,000 units, Windows, Release), each system
timed with the simulation's system observer: separation (pushing crowded units
apart) was 7.6 ms of a 10.2 ms tick, combat 2.1 ms, movement 0.5 ms.

Four changes that give the same answers with less work: a lookup table for each
cell's units, a cheap rejection for pairs too far apart to touch, divisions only
for the pairs that use them, and a count before a free-spot check in a packed
crowd.

| ms | Before | After |
|---|---:|---:|
| separation, average | 7.6 | 6.6 |
| tick, average | 10.3 | 9.2 |
| tick, p95 (three runs after) | 18.1 to 19.0 | 17.2 to 17.3 |

The benchmark's final state hash and the golden matches are unchanged.

What is left is the work the rule itself asks for: about 170,000 neighbor pairs
a tick, and about 260 stuck units a tick each trying 96 spots and finding none.
Cutting those would change how crowds behave.

## Loading and video memory (2026-12-13)

Windows, RTX 4070 Ti SUPER, 1920x1080. Textures were 1.7 GB of 1.85 GB of video
memory, and the 38 tree impostor atlases about 730 MB of that, stored
uncompressed. They are now imported as VRAM textures (BC7 on desktop), which
`.gitignore` keeps by tracking their `.import` files.

| | Before | After |
|---|---:|---:|
| Video memory at the main menu | 1,198 MB | 469 MB |
| Video memory in a match | 1,840 MB | 1,106 MB |
| Loading the menu scene | 1.5 s | 0.9 s |
| Starting the match | 2.3 s | 2.2 s |

Screenshots over a forest at 120 m and 420 m differ in brightness by 0.2 of 255
on average. The ordinary (S3TC) format saves the same memory but drew the trees
about 4% darker, so it was not used.

Not measured: macOS, whose OpenGL lacks BC7; Godot should unpack the textures
there, which would save no memory. Not done: unit model textures (about 440 MB,
also uncompressed), and loading only the models a match needs.

## Large armies zoomed out (2026-12-14)

Windows, RTX 4070 Ti SUPER, 1920x1080, vsync off. With 800 standing units at
1,500 m the overlay's markers were most of the frame: each drew its leader, dot
and symbol as vectors, about eight draw calls a unit, and hiding the overlay
alone took the frame from 54 to 21 ms. The pieces are now rasterized once into a
shared texture (`strategic_symbol_atlas.gd`) and drawn as rectangles the
renderer batches. Range circles are gathered at the outlines' redraw rate (ten
times a second, and at once when a unit arrives or dies) instead of every frame,
and the overlay's list of symbols is built only when a contract reads it.

`tools/battle_benchmark.gd`, one run each:

| 800 added units | fps before | after |
|---|---:|---:|
| 1,500 m | 18 | 52 |
| 420 m | 23 | 34 |

A probe at 1,500 m: renderer CPU 27 to 29 ms before the atlas, 2.5 ms after, and
`_update_range_envelopes` about 7 to 1.8 ms. Screenshots of every unit type,
friendly and enemy, at 2560x1440 look the same before and after.

What is left at 1,500 m is script: moving unit views (about 5 ms), placing the
markers (about 5 ms), hover and magnifier (2 ms). Not measured: moving or
fighting crowds at this distance, other GPUs, macOS.

## Large battles closer in (2026-12-14)

Windows, RTX 4070 Ti SUPER, 1920x1080, vsync off, camera at 420 m. In a fight of
400 a side, two thirds of the 16,000 draw calls were shadow passes: some unit
models have many materials (anti-air 13, engineer 10, tank 7), and each was
drawn once per material in every shadow cascade. A model with several materials
now casts from a one-surface copy of its geometry (`shadow_proxy.gd`), built as
the match starts.

`tools/combat_benchmark.gd`, 400 a side, one run each, back to back:

| Phase | fps before | after | draw calls before | after |
|---|---:|---:|---:|---:|
| standing (400) | 66 | 80 | 6,431 | 3,890 |
| moving (400) | 58 | 62 | 6,431 | 3,890 |
| fighting (800) | 33 | 43 | 16,628 | 7,218 |

The fighting figure of 43 fps under "Per-unit script work" (2026-12-13) is not
comparable: move orders over 256 units were then refused, so much less of the
two sides fought (47 dead against 141 or more now). Timings on this machine also
doubled in runs made while other work was loading it.

The terrain shader is unshaded, so no unit casts a shadow on the ground; unit
shadows show only on other models. Turning them off would save more.

Still open in the fight: moving unit views (about 6 ms a frame) and the visible
passes of the multi-material models. The magnifier costs next to nothing.

## Texture memory and the cases not measured before (2026-12-16)

Model, tree and terrain textures were imported uncompressed. They are now
GPU-compressed (normal maps marked as such). At match start, texture memory
went from 995 to 654 MB and video memory from 1,157 to 798 MB; a close-up of
all 40 sourced models looked the same before and after. An existing checkout
must re-import once: `tools/import_assets.ps1`, which the launch scripts run,
does it when asset settings change (about 50 s).

Measured before that change, 1920x1080, RTX 4070 Ti Super:

| case | fps | draws |
|---|---|---|
| 400 moving, 1,500 m | 65 | 516 |
| 800 fighting, 1,500 m | 39 | 543 |
| 800 fighting, 2,500 m | 41 | 567 |
| 200 aircraft, 420 m / 1,500 m | 110 / 137 | 3,649 / 2,345 |
| 100 ships, 420 m / 1,500 m | 192 / 280 | 1,519 / 313 |

Aircraft and ships need nothing. Fighting zoomed out is the slowest case and is
script time, not rendering (renderer CPU 2 ms, GPU 4 to 5 ms).

### Per-frame script cost

800 units at 1,500 m, 1920x1080, same scripts before and after:

| | frame before | after | unit update before | after |
|---|---|---|---|---|
| standing | 25.3 ms | 20 ms | 5.5 ms | 2.9 ms |
| moving | 32 ms | 26 ms | 9.5 ms | 7.9 ms |

The unit update no longer moves a node that has not moved or repeats its level
of detail check when the camera has not, and map symbols look up the ground
under aircraft only. What is left for moving units is mostly the engine passing
each new position to the node's parts (about 4 us a unit).

Not changed: the magnifier inset costs about 9 ms in a crowd (about 5,000
draws of the units under the cursor). Making it cheaper means redrawing it less
often, which the player would see.
