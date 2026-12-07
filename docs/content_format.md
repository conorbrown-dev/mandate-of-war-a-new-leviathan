# Game Content Formats

Game content uses open formats: JSON, YAML, PNG, JPEG, SVG and glTF binary. Do
not add custom binary content. Game replays are saved output, not content.

## Fuel depots

`godot/project/scenarios/fuel_depots.json` lists each depot with its `id`, `name`,
`kind` (`civilian` or `military`), `position` and `stock`. An optional `owner` is
the id of the faction that holds it at the start. Ids must not match a material
site.

## Power grid

A scenario names its grid with `"power_grid": "res://scenarios/<file>.json"`
(Broken Strait uses `power_grid.json`). Without it a match has no grid and Power
stays as set. The file lists `nodes` and `lines`:

- A node has an `id` (1 to 65535), a `kind`, a `name` and a `position`. A
  `station` has `output_mw` and an optional `owner` faction id (none means
  civilian). A `load` is a side's command post: it needs an `owner` and has
  `demand_mw`. A `junction` only joins lines.
- A line has an `id` (1 to 65535), the node ids `from` and `to`, a `kind`
  (`wood` or `steel`), an optional `owner`, and optional `via` points where its
  route bends. `reason` records why it is wood or steel.
- `known_to` on a node or line lists the faction ids that know of it when the
  match starts. A side always knows its own.

Use `steel` for a line that leaves a station, serves a large city or large
structure, or crosses wide water, and `wood` otherwise; the `power_grid`
contract checks the station and water cases.

## Units and factions

`data/unit_faction_stats.json` is the only definition of units and factions.
There is no fallback copy in code, and missing or invalid data stops the game
with an error. To add a unit, add one entry to `unit_types`; no code changes are
needed unless it needs a new `visual_id`, which is defined in
`godot/project/visuals/visual_definitions.json`.

| Field | Meaning |
| --- | --- |
| `id` | Unique integer from 0 to 255, used in commands and scenarios |
| `type` | Unique text key, used by other data files |
| `faction` | Owning faction key |
| `material_cost`, `build_time_seconds`, `hp`, `speed` | Core stats |
| `view_range` | Sight. A unit only fires at what it can see |
| `intel_range` | Optional radar/intel radius in metres, 0–10,000; default 0 disables it. Terrain blocks ground contacts; airborne contacts use the sky layer. Grants anonymous coarse contacts only, never visual sight, identity or firing permission |
| `weapon` | `damage`, `range`, `fire_rate` (seconds between shots), `projectile_speed`, `aoe_radius`, `lead_bias`, and `targets`: which of `"ground"` and `"air"` it can engage, as the real system can (a tank gun cannot engage a jet in flight; a surface-to-air missile cannot engage a tank). An empty list means unarmed. Default `["ground"]`. An aircraft is an air target from take-off to touch-down |
| `capabilities` | Territorial actions |
| `construction_unit` | True for units that need a buildable site |
| `support_unit` | True for long-range support (tactical missile launchers). The AI does not build these as its fighting line |
| `submerged_detection_range` | Naval units only, metres, above 0 and up to 10,000. Marks a submarine: a side sees it only while one of its own ships or ground units is within this range (as well as having sight of the spot); aircraft and radar never find it. Keep it at least the weapon range, so whatever the boat attacks can find it |
| `fuel_per_km` | Fuel a ground vehicle draws from its side's store per kilometre driven, when the scenario sets `ground_vehicles_burn_fuel`. Default 0 |
| `group_size` | Fighting ground vehicles only: how many one order brings, 1–16. They stand, move and fight as one group, every order to one of them goes to all of them, the order costs each member's price, and each member holds a slot under the unit cap. Default 0, which uses `economy.ground_group_size` in `data/balance.json` (4). Infantry formations, aircraft, ships, engineers and cargo transports are never grouped; an infantry formation counts its `figures` toward the cap |
| `footprint_radius` | Ground units: half the hull length in metres, 0.5–50, default 4. Separation keeps two units' centres at least the sum of their radii apart |
| `cargo_transport` | True for the unarmed aircraft that flies a side's fuel shipments in. It cannot be ordered and is left out of Strategic Command. Default false |
| `airdrop` | True for light ground units a transport can drop by parachute (paratroop drops). Default false |
| `nato_symbol` | Build catalog symbol: an id in the UI NATO icon registry (`assets/ui/symbols/nato/index.json`) |
| `strategic_icon` | APP-6 function drawn on the map-scale symbol (`nato_map_symbol.gd`). One of `armour`, `sp_artillery`, `air_defense`, `missile`, `recon`, `engineer` (land), `fighter`, `recon_aircraft`, `cargo_aircraft`, `attack_helicopter` (air), `naval_surface` (sea). The frame comes from this dimension and the viewer's affiliation |

Set `view_range` at least as high as `weapon.range`, or the extra range is unused.

`faction_start_data` holds faction names, starting resources and cost modifiers.
`data/research_projects.json` is content for strategic authorization, which
happens outside the skirmish.

## Terrain

`tools/generate_terrain.py` writes both files to `godot/project/scenarios/`:

- `terrain.json`: heights in meters, as `{"format":"heightfield","version":1,
  "width":W,"height":H,"heights":[...]}` in row order.
- `terrain_masks.png`: RGBA, where R is rivers, G is forest density, B is baked
  light and A is ground variation.

Maps exported by the map editor use the same `terrain.json` format beside their
YAML files.

## Structures

The `structures` section of `data/balance.json` sets the structure rules.
`build_cells_per_nav_cell` (1–64, now 4) is how many build cells span one
ground nav cell, so a build cell is 31.25 m on a 40 km theatre. Each
structure's footprint in metres is rounded up to whole build cells: the 60 m
outpost, radar mast and floodlight take 2×2 cells (62.5 m) and the airfield
8×24 (250 × 750 m). A side with an even number of cells centres on a grid
line, an odd side on the middle of a cell. Sites may touch edge to edge, but
not overlap, and not share a terrain height sample while either needs
earthworks. Units are kept off a structure's nav cells from the moment its
construction starts. Map sites (Materials sites, fuel depots, command posts)
are placed by the scenario and not snapped.

## Balance

`data/balance_matchups.json` sets the budget and each faction's standard army.
`rts_balance_benchmark` fights every pairing on equal budgets from both sides of
the field, and runs in CTest as `faction_balance`. A score is the value left by
the first faction minus the second, as a share of the budget. The test fails
beyond `tolerance`. Scores can move sharply on small changes, so rerun it after
any unit data edit.

## AI styles and difficulty

`data/ai_doctrines.json` lists the AI's styles (`doctrines`) and difficulty
levels (`difficulties`). A style decides what the AI wants to do: wave sizes, a
home guard that never leaves, how far out it defends, which units it buys
(`cheapest`, `strongest` or `mixed`), how many scouts it keeps, how often it
flies recon, whether it saves for the next flight, and whether it waits to find
the enemy before attacking. A difficulty decides how well it does it: how often
it thinks, how long a new contact takes to register, how many unit orders it gives
per decision (0 for no limit), when damaged units head home (0 for never) and how
soon a scout is sent somewhere new.

Neither may grant extra resources or vision. A style whose wave numbers are 0
uses the scenario's `ai.assault` numbers. Every field is required, and an
unknown key, an out-of-range value or a default that names nothing stops the
game from loading the file. A scenario picks its enemy with `ai.doctrine` and
`ai.difficulty`; the `RTS_AI_DOCTRINE` and `RTS_AI_DIFFICULTY` environment
variables override it.

## Match records

Each finished match is written as JSON to `user://match_records/` (or
`RTS_MATCH_RECORD_DIR`). A record holds:

- `info`: the scenario, the AI style and difficulty, the factions and start time.
- `commands`: every order that ran, as `[tick, faction, type, entity, x, y, extra]`.
  `x` and `y` are the encoded command values; divide by `command_position_scale`
  for meters.
  A BUILD (type 3) with bit `0x40000000` in `extra` orders a structure (type in
  the low byte) from a construction unit; bit `0x20000000` orders a paratroop
  drop of that unit type at `x`, `y` from the command post. MOVE uses bit
  `0x80000000` for a queued waypoint.
- `actions`: calls that changed the match outside the command queue, such as
  queueing a structure or calling in a delivery, with their arguments.
- `state_hashes`: a hash of the simulation every second. A playback must match
  every one.
- `samples`: every 10 seconds, each faction's units, fighting units, materials
  and army centre.
- the result, match length and the tick each side first sighted the enemy.

## Radio alerts

`godot/project/audio/radio/radio_catalog.json` (`schema_version` 1) defines what
the command network says. The game reads it at start; a catalog with another
schema version is refused and the built-in one kept.

- `voice_sets`: one per faction voice. `faction` is the faction id, `direction`
  is a note for whoever picks the voice, and `elevenlabs` (voice id, model,
  settings) is used only by `tools/generate_radio_voice.py`.
- `severities`: `rank` (0 is most important), `max_age_seconds` (older reports
  are dropped) and `preempts` (may cut in on a lower line).
- `categories`: id to display name. Players can switch each one off.
- `grid.cell_m`: size of a grid cell for `{grid}`.
- `events`: each has a stable `id`, `category`, `severity` and:
  - `status`: `active`, or `parked` with a `needs` note for alerts whose game
    system does not exist. Parked alerts have no `native_kind`.
  - `native_kind`: the `RadioEventKind` number it presents.
  - `cooldown_seconds` and `dedupe` (`event`, or `sector` for one per grid cell).
  - `lines`: voice set to a list of variants. A spoken line may use only
    `{cardinal}`.
  - `fallback`: text for a faction with no line. `plain`: text when the report
    has no reference point, so no direction can be given.
  - `detail`: a second text line; may use `{bearing}`, `{range_km}`, `{grid}`
    and `{cardinal}`. It is dropped when any of them is unknown.
  - `focus`: whether clicking the report moves the camera to it.

Recorded lines are listed in `voice_manifest.json` beside the catalog, written
by the generator: clip id (`<voice_set>/<event>.v<variant>[.<compass code>]`),
resource path, text, voice id, model, settings, hashes and processing steps. A
line with no entry there is shown as text.
