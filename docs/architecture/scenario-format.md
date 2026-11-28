# Scenario set-up as content: a proposal

> **Status, 2026-11-28:** the format was approved and built in steps S12g to S12j.
> The text below is the proposal as written and is not a description of today's
> code: "today", "nothing here is built" and the method counts are all out of
> date. What was built, and where it differs (the layout generator is in the
> simulation; `terrain.json` and `power_grid.json` stayed under
> `godot/project/scenarios/`), is in the S12g to S12j rows of `migration-plan.md`
> and in `README.md`.

Status when written: **proposal for your decision** (for S12g onward in `migration-plan.md`).

## The problem in one paragraph

A match starts today by `main.gd` making about 31 kinds of live call into the simulation:
spawn this base, add that resource site, lay this road, block that patch of ground. Some of
the values come from JSON (`commander_start_skirmish.json`, `power_grid.json`,
`fuel_depots.json`), some from constants in GDScript (`MATERIAL_SITES`, the 5000 starting
Materials and fuel, the road and settlement tuning), and some are *generated* in GDScript
with Godot's `RandomNumberGenerator` (the public road network, the settlements, and every
civilian building, each of which calls `block_civilian_area` and so changes where units can
drive). Two machines running the same scenario can therefore start different worlds, and a
replay or save cannot say how its world began. The fix is the one CLAUDE.md already states:
a match begins from an **initial world built from content**, not from live calls.

## What exists today

| Piece | Where it lives now | What it feeds in the simulation |
|---|---|---|
| Theater size, landmasses, terrain file | `scenarios/<id>.json` | `configure_world_size`, `configure_theater_landmasses`, `load_terrain_heightmap` |
| Sides: faction, spawn, start units, AI style and assault plan | same JSON | `create_faction_base`, `create_unit_with_type`, `ai_set_style`, `ai_configure_assault` |
| Engineer start position search (offsets in rings of 500 m) | GDScript (`_find_engineer_spawn`) | `create_unit_with_type` |
| Starting Materials and fuel (5000 each) | GDScript constants | `economy_add_*`, `reinforcement_delivery_set_resources` |
| Materials sites (4 of them) | GDScript constant `MATERIAL_SITES` | `economy_add_resource_node`, `economy_assign_material_site` |
| Fuel depots | `fuel_depots.json` | `economy_add_resource_node`, `economy_assign_fuel_depot` |
| Power grid | `power_grid.json` | `power_add_node`, `power_add_line` |
| Ports, transport routes, rule switches | scenario JSON | `port_add`, `configure_transport_route`, `forces_by_transport_set`, `ground_fuel_burn_set` |
| Victory rule and key sites | scenario JSON | `match_begin`, `match_configure_key_sites` |
| **Public roads** | GDScript generator, Godot RNG seeded `7700 + map_size_km` | `add_public_road` |
| **Settlements and civilian buildings** | GDScript generator, Godot RNG seeded `91000 + map_size_km`, plus `civilian_dressing.json` | `block_civilian_area` |
| Map size option (a multiplier on every position) | GDScript `MapScale` | applied to positions before the calls |

The rows in bold change what units can do, so they are rules, not decoration.

## Principles

1. **One scenario is data.** Everything the simulation needs to start is in files; nothing
   about the start is decided in GDScript.
2. **Presentation stays out of the rules.** Scene paths, colours, display names and model
   choices stay in the Godot project. The simulation gets positions, sizes, owners and numbers.
3. **Generation is a pure function.** Roads and settlements come from
   `generate_layout(scenario, seed)` using the project's PCG32 and integer or fixed-point
   arithmetic. Same input, same output, on every machine. Its output is a plain list that is
   stored with the match (and hashed), and the presentation reads it back instead of
   generating its own.
4. **No live set-up calls.** The 31 SETUP bridge methods become internal; the bridge gets one
   entry point.
5. **Order is part of the contract.** The world is built in a fixed sequence (below), so
   entity ids come out the same every time.

## Proposed files

```
data/scenarios/broken_strait/
    scenario.json         the briefing, sides, rules, victory, AI plan, economy, references
    sites.json            Materials sites and fuel depots (merges fuel_depots.json and MATERIAL_SITES)
    power_grid.json       as today
    terrain.json          as today (the heights; converted to fixed point when the terrain slice runs)
    layout.json           generation parameters and the seeds
    settlements.json      building footprints and clusters (the rules half of civilian_dressing.json)
godot/project/scenarios/broken_strait.presentation.json
                          names, colours, scene paths, descriptions (the Godot half)
```

Today's files move from `godot/project/scenarios/` to `data/scenarios/` so the headless
runner, the tests and Godot all read the same bytes.

## `scenario.json`, field by field

```json
{
  "version": 2,
  "id": "broken_strait",
  "theater": {
    "size": [40000, 40000],
    "landmasses": [
      {"id": "west", "center": [-12500, 0], "size": [14000, 38000]},
      {"id": "east", "center": [12500, 0],  "size": [14000, 38000]}
    ],
    "terrain": "terrain.json",
    "terrain_scale": 1.0
  },
  "economy": {
    "start": {"materials": 5000, "fuel": 5000},
    "storage": {"materials": 5000, "fuel": 5000},
    "production_line": {"build_speed": [100, 100], "max_jobs": 5}
  },
  "sides": [
    {"faction": 0, "role": "player", "spawn": [-12500, 0],
     "base": "command_post",
     "engineer": {"type": 8, "search": {"first": [0, "gate"], "ring_m": 500, "rings": 8}},
     "units": [{"type": 0, "count": 1}]},
    {"faction": 1, "role": "ai", "spawn": [-15000, -6500],
     "base": "command_post",
     "engineer": {"type": 8, "search": {"first": [0, "gate"], "ring_m": 500, "rings": 8}},
     "units": [{"type": 3, "count": 1}],
     "ai": {"doctrine": "balanced", "difficulty": "normal",
            "assault": {"search_area": [-19500, -19000, -5500, 19000], "first_wave": 6, "wave_growth": 4, "max_wave": 24}}}
  ],
  "rules": {
    "forces_by_transport": true,
    "ground_vehicles_burn_fuel": true,
    "unit_cap_per_player": null
  },
  "transport": {"routes": [ {"faction": 0, "road": {"entry": [-12150, 4200], "terminal": [-12150, 650]}, "rail": {"entry": [-13000, 4200], "terminal": [-13000, 650]}} ]},
  "ports": [ {"id": 1, "quay": [-5700, 11000], "berth": [-5300, 11000], "entry": [-5300, 17500], "owner": -1} ],
  "sites": "sites.json",
  "power_grid": "power_grid.json",
  "layout": "layout.json",
  "victory": {"type": "command_center_or_key_sites", "key_sites": [900, 903, 913], "required": 2, "hold_seconds": 120},
  "record": {"scenario": "broken_strait"}
}
```

Notes:

- `sides[].engineer.search` makes the engineer-start search data instead of GDScript: first
  try just outside the command post's gate, then rings of candidates, taking the first that
  passes `validate_engineer_placement`. The simulation runs it, in a fixed direction order.
- `economy` replaces `_setup_economy_for_player_1` and the two `set_resources` calls. The
  AI gets exactly what the player gets unless the scenario says otherwise, and the file says so.
- Names, descriptions and objectives text move to the presentation file; ids stay here.
- Everything else already exists in the current JSON and keeps its meaning.

## `sites.json`

```json
{"sites": [
  {"id": 900, "kind": "materials", "position": [-10500, -3500], "amount": 50000, "owner": -1},
  {"id": 902, "kind": "materials", "position": [-17500, -8500], "amount": 50000, "owner": 1},
  {"id": 910, "kind": "fuel_depot", "position": [-9000, 1200], "amount": 8000, "owner": -1}
]}
```

`owner` says who holds a site when the match starts (today an extra `assign_*` call). Colours
and names live in the presentation file, keyed by id.

## `layout.json` and `settlements.json`

```json
{"seed": 7700, "streams": {"roads": 1, "settlements": 2},
 "roads": {"neighbours": 5, "max_length_m": 9000, "min_length_m": 100, "extra_share_percent": 20},
 "settlements": {"per_km2_milli": 12, "max": 48, "clearance_m": 40},
 "clusters": [ {"center": [-12000, 2500], "spread": [400, 350], "count": 14, "seed": 11} ]}
```

```json
{"building_types": [ {"id": "low_block", "footprint": [60, 50], "block_radius_m": 19, "weight": 3} ]}
```

The numbers today in `main.gd` (`PUBLIC_ROAD_NEIGHBOURS`, `PUBLIC_ROAD_MAX_LENGTH`,
`PUBLIC_ROAD_EXTRA_SHARE`, `GENERATED_SETTLEMENTS_PER_KM2`, `MAX_GENERATED_SETTLEMENTS`) become
fields. Shares and densities are integers (percent, thousandths) so no float parsing is
involved. The block radius is a stored number, not `max(size) * 0.32` computed at run time.

## How it is built

`mow_content` loads and validates these files into plain structs (`ScenarioDefinition`,
`SiteDefinition`, `LayoutDefinition`...) and computes a content hash over their canonical
form. `mow_sim` has one entry point, `build_world(const ScenarioDefinition&, seed)`, which
does these steps, always in this order:

1. world size, landmasses, terrain
2. rule switches (transport, fuel burn, unit cap)
3. economy: stores, production lines, starting stock
4. bases, then engineers (side 0, then side 1)
5. start units
6. Materials sites, then fuel depots, then ownership at start
7. power grid
8. ports and transport routes
9. generated layout: roads, then settlements and their blocked ground
10. victory rule, AI style and assault plan, `match_begin`

Entity ids are handed out in that order, so they are the same every time. The bridge then
exposes `scenario_start(id, seed)` plus read-only queries (`world_manifest()`) that return what
the presentation needs to draw: base positions, sites, roads, settlements, ports. The 31 SETUP
methods leave the bridge, and `setup_max` joins the ratchet at 0.

## What will change for you

- **The generated layout will differ from today's.** Godot's RNG and the new PCG32 give
  different numbers, and the new generator uses integer arithmetic. The roads still join every
  town and site by the shortest straight links and close a few loops; settlements keep the same
  density and clearance. I would show you the old and new map side by side, with counts, before
  anything replaces the old one. Both are deterministic; only the new one is the same on every
  machine and in every replay.
- Starting resources, sites, ports, power grid and victory stay exactly as authored.
- The map-size option still works: positions scale by a `scale` argument to `build_world`.
- Godot's start-up code shrinks to: call `scenario_start`, then read `world_manifest()` and
  draw it.

## Proposed slices

| Slice | Work | Gameplay change |
|---|---|---|
| S12g | `ScenarioDefinition` structs and loader in `mow_content`; `build_world` for everything except the generated layout; the data files above; a test that the built world equals today's (same entities, sites, ports, grid, rules) | none, golden exact |
| S12h | PCG32 road and settlement generator in `mow_content`, tests for determinism and invariants (connected, on land, no overlaps), before and after report | layout changes, **needs your approval** |
| S12i | `scenario_start` and `world_manifest` on the bridge; `main.gd` switches; the SETUP methods leave the bridge; Godot scenarios updated | none beyond S12h |

## Questions for you

1. **Move the files** from `godot/project/scenarios/` to `data/scenarios/<id>/`? (Godot would
   read them through the bridge instead of `res://`.)
2. **Presentation split.** Are names, colours and scene paths in a separate Godot-side file
   (above), or would you rather keep one file and have the simulation ignore those fields?
   Separate is cleaner for the content hash: changing a colour should not change the hash.
3. **Layout change.** Accept that the generated roads and settlements will look different once
   they are deterministic, subject to your seeing them first?
4. **Fixed starting resources.** Keep 5000 / 5000 and the same stock for both sides as data in
   the scenario (as proposed), or do you want asymmetric starts available now?
5. **Map-size option.** Keep it as a scale applied while building the world, or retire it in
   favour of authored scenarios per size?
6. **Terrain.** The 665 KB JSON heightfield stays as is until the terrain slice (S15) converts
   heights to fixed point; fine?
