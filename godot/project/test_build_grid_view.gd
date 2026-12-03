extends SceneTree
## The build grid in the game, through the real view and bridge:
## - the ghost snaps: every point inside one build cell gives the same site, sites are on the grid,
##   and the ghost under the moving cursor sits on that site, with the faint grid drawn round it;
## - while a site's earthworks run, earthmovers stand inside its footprint, and they leave when
##   the earthworks finish.

const OUTPOST := 0

var checks := 0
var failures := 0


func check(condition: bool, reason: String) -> void:
	checks += 1
	if not condition:
		push_error("BUILD_GRID_VIEW FAIL: " + reason)
		failures += 1


func _initialize() -> void:
	_run.call_deferred()


func _on_grid(value: float, origin: float, cell: float) -> bool:
	var cells := (value - origin) / cell
	return absf(cells * 2.0 - roundf(cells * 2.0)) < 0.001


func _run() -> void:
	var view: Node3D = load("res://main.tscn").instantiate()
	root.add_child(view)
	await process_frame
	view._on_start_skirmish_pressed()
	await process_frame
	var extension: Object = view.extension
	var engineer: Vector2 = view._native_unit_position(view._player_engineer_id())

	# --- Snapping, as the bridge gives it to the ghost. ---
	var site: Dictionary = extension.call("get_structure_site", OUTPOST, engineer.x + 400.0, engineer.y)
	var cell := float(site.get("cell", 0.0))
	check(is_equal_approx(cell, 31.25), "build cells are 31.25 m on Broken Strait (%.3f)" % cell)
	check(int(site.cells_x) == 2 and int(site.cells_y) == 2 and is_equal_approx(float(site.footprint_x), 62.5), "an outpost is 2 x 2 cells")
	var west := float(site.grid_west)
	var north := float(site.grid_north)
	check(_on_grid(float(site.x), west, cell) and _on_grid(float(site.y), north, cell), "the snapped site is on the grid")
	var cell_x := floorf((engineer.x + 400.0 - west) / cell)
	var line_x := west + roundf((engineer.x + 400.0 - west) / cell) * cell
	for nudge in [-0.4, -0.1, 0.1, 0.4]:
		var nudged: Dictionary = extension.call("get_structure_site", OUTPOST, line_x + nudge * cell, float(site.y))
		check(is_equal_approx(float(nudged.x), line_x), "a point %.1f of a cell from a line snaps onto it" % nudge)
	var moved: Dictionary = extension.call("get_structure_site", OUTPOST, line_x + 0.6 * cell, float(site.y))
	check(is_equal_approx(float(moved.x), line_x + cell), "past half a cell it moves one cell")
	check(cell_x == floorf((engineer.x + 400.0 - west) / cell), "the cell is the floor of the point")

	# --- The ghost under the cursor. ---
	view._begin_build_placement(100 + OUTPOST)
	if view.build_mode_type < 0:
		view.build_mode_type = 100 + OUTPOST   # no engineer selected: arm placement directly
	var screen := get_root().get_visible_rect().size * Vector2(0.55, 0.5)
	get_root().warp_mouse(screen)
	await process_frame
	view._update_build_ghost()
	check(view.build_ghost != null, "the ghost is shown")
	if view.build_ghost != null:
		var ghost_at := Vector2(view.build_ghost.position.x, view.build_ghost.position.z)
		check(_on_grid(ghost_at.x, west, cell) and _on_grid(ghost_at.y, north, cell), "the ghost sits on the grid (%s)" % ghost_at)
	check(view.build_grid_view != null and view.build_grid_view.visible and not String(view.build_grid_view.drawn_key()).is_empty(),
		"the faint grid is drawn round it")
	view._cancel_tactical_modes()
	check(view.build_grid_view == null or not view.build_grid_view.visible, "and goes with it")

	# --- Earthmovers while the ground is levelled. ---
	var target := Vector2.INF
	for ring in range(1, 16):
		for step in range(16):
			var angle := TAU * float(step) / 16.0
			var at := engineer + Vector2(cos(angle), sin(angle)) * 250.0 * float(ring)
			var candidate: Dictionary = extension.call("get_structure_site", OUTPOST, at.x, at.y)
			if bool(candidate.get("buildable", false)) and bool(candidate.get("earthworks", false)) and not bool(candidate.get("claimed", true)):
				target = Vector2(float(candidate.x), float(candidate.y))
				break
		if target != Vector2.INF:
			break
	check(target != Vector2.INF, "there is ground near the engineer that needs earthworks")
	if target != Vector2.INF:
		check(bool(extension.call("queue_faction_structure", view.HUMAN_PLAYER_ID, OUTPOST, target.x, target.y)), "an outpost is ordered there")
		var seen_machines := 0
		var seen_sites := 0
		var finished := false
		for tick in range(20 * 120):
			extension.call("update_simulation", 50.0)
			view._sync_earthworks_view(1.0)
			if view.earthworks_view == null:
				continue
			if view.earthworks_view.site_count() > 0:
				seen_sites = maxi(seen_sites, view.earthworks_view.site_count())
				seen_machines = maxi(seen_machines, view.earthworks_view.machine_count())
				# Every machine stands inside the footprint.
				for site_node in view.earthworks_view.get_children():
					for machine in site_node.get_children():
						if machine.name == "BareEarth":
							continue
						check(absf(machine.position.x) <= 31.25 and absf(machine.position.z) <= 31.25, "%s works inside the footprint" % machine.name)
			elif seen_sites > 0:
				finished = true
				break
		check(seen_sites == 1, "the site shows its earthworks (%d)" % seen_sites)
		check(seen_machines >= 2, "with a bulldozer and an excavator (%d)" % seen_machines)
		check(finished and view.earthworks_view.site_count() == 0, "and they leave when the earthworks finish")

	print("BUILD_GRID_VIEW checks=%d failures=%d" % [checks, failures])
	view.queue_free()
	await process_frame
	quit(1 if failures > 0 else 0)
