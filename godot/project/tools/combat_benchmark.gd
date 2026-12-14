extends SceneTree
## Rendered cost of crowds that stand, move and fight, on the active graphics
## adapter, with where the frame's script time went. Needs a window (no
## --headless) and MANDATE_DEBUG_BRIDGE=1, to place the units.
##   MANDATE_DEBUG_BRIDGE=1 godot --path godot/project --resolution 1920x1080 --script res://tools/combat_benchmark.gd
## RTS_COMBAT_UNITS lists the units a side (default "50,100,200,400").
## RTS_COMBAT_DISTANCE is the camera distance in metres (default 420).
## It stops with an error if the window is not being drawn.

const SETTLE_FRAMES := 60
const SAMPLE_FRAMES := 300
const SPACING := 12.0
const FRIENDLY_TYPES := [0, 1, 2]
const ENEMY_TYPES := [3, 4, 5]


func _init() -> void:
	call_deferred("_run")


func _run() -> void:
	DisplayServer.window_set_vsync_mode(DisplayServer.VSYNC_DISABLED)
	Engine.max_fps = 0
	var counts := OS.get_environment("RTS_COMBAT_UNITS")
	for side_count in (counts if not counts.is_empty() else "50,100,200,400").split(","):
		for phase in ["standing", "moving", "fighting"]:
			if not await _measure(int(side_count), phase):
				quit(1)
				return
	quit(0)


# Each phase starts a fresh match, so one phase's dead do not thin the next.
func _measure(side_count: int, phase: String) -> bool:
	var main: Node = load("res://main.tscn").instantiate()
	root.add_child(main)
	await process_frame
	main._on_start_skirmish_pressed()
	var started := Time.get_ticks_msec()
	while not main.match_started or main.terrain_vegetation == null or main.terrain_vegetation.building:
		await process_frame
		if Time.get_ticks_msec() - started > 240000:
			print("COMBAT_BENCHMARK_ERROR the match did not finish loading")
			return false
	var distance := float(OS.get_environment("RTS_COMBAT_DISTANCE")) if not OS.get_environment("RTS_COMBAT_DISTANCE").is_empty() else 420.0
	main.target_camera_distance = distance
	main.camera_distance = distance
	var centre := _open_ground(main, Vector2(main.camera_target.x, main.camera_target.z))
	if centre == Vector2.INF:
		print("COMBAT_BENCHMARK_ERROR no open ground away from the command posts")
		return false
	main.camera_target.x = centre.x
	main.camera_target.z = centre.y
	var ids := PackedInt32Array()
	var columns := 20
	# Two blocks facing each other: within weapon range to fight, far apart otherwise.
	var gap := 150.0 if phase == "fighting" else 1200.0
	for side in range(2):
		if side == 1 and phase != "fighting":
			break
		var types: Array = FRIENDLY_TYPES if side == 0 else ENEMY_TYPES
		for index in range(side_count):
			var back := gap * 0.5 + float(index / columns) * SPACING
			var world := centre + Vector2((index % columns - columns * 0.5) * SPACING, -back if side == 0 else back)
			var entity: int = main.extension.call("create_unit_with_type", world.x, world.y, types[index % types.size()], side)
			if entity < 0:
				print("COMBAT_BENCHMARK_ERROR could not create unit %d of side %d" % [index, side])
				return false
			ids.append(entity)
	for _frame in range(SETTLE_FRAMES):
		await process_frame
	if phase == "moving":
		# One order takes at most 256 units, so send them in batches, a tick apart.
		for first in range(0, ids.size(), 200):
			var batch := ids.slice(first, first + 200)
			if int(main.extension.call("issue_move_commands", batch, 0, centre.x + 800.0, centre.y - 600.0 - float(first), SPACING, false)) != batch.size():
				print("COMBAT_BENCHMARK_ERROR a move order was refused")
				return false
			for _frame in range(30):
				await process_frame

	var times := PackedFloat32Array()
	var render_ms := 0.0
	RenderingServer.viewport_set_measure_render_time(root.get_viewport_rid(), true)
	var drawn := Engine.get_frames_drawn()
	main.frame_laps = {}
	var last := Time.get_ticks_usec()
	for _index in range(SAMPLE_FRAMES):
		await process_frame
		var now := Time.get_ticks_usec()
		times.append(float(now - last) / 1000.0)
		last = now
		# The renderer's own CPU time.
		render_ms += RenderingServer.viewport_get_measured_render_time_cpu(root.get_viewport_rid())
	drawn = Engine.get_frames_drawn() - drawn
	if main.match_finished:
		print("COMBAT_BENCHMARK_ERROR the match ended while measuring %s with %d a side" % [phase, side_count])
		return false
	if drawn < SAMPLE_FRAMES * 0.9:
		print("COMBAT_BENCHMARK_ERROR only %d of %d frames were drawn" % [drawn, SAMPLE_FRAMES])
		return false
	var alive := 0
	for entity in ids:
		var health: Variant = main.extension.call("get_unit_health", entity)
		alive += 1 if health != null and not health.is_empty() and float(health[0]) > 0.0 else 0
	var total := 0.0
	for value in times:
		total += value
	times.sort()
	var parts := PackedStringArray()
	for part in main.frame_laps:
		parts.append("%s=%.2f" % [part, float(main.frame_laps[part]) / 1000.0 / SAMPLE_FRAMES])
	print("COMBAT_BENCHMARK phase=%s side=%d alive=%d/%d seconds=%.1f fps=%.1f p95_ms=%.1f worst_ms=%.1f draws=%d render_cpu_ms=%.1f loop_ms: %s" % [
		phase, side_count, alive, ids.size(), total / 1000.0, 1000.0 * SAMPLE_FRAMES / total,
		times[int(SAMPLE_FRAMES * 0.95)], times[SAMPLE_FRAMES - 1],
		root.get_viewport().get_render_info(Viewport.RENDER_INFO_TYPE_VISIBLE, Viewport.RENDER_INFO_DRAW_CALLS_IN_FRAME),
		render_ms / SAMPLE_FRAMES, " ".join(parts)])
	var folder := OS.get_environment("RTS_COMBAT_SCREENSHOTS")
	if not folder.is_empty():
		root.get_texture().get_image().save_png(folder.path_join("%s_%d.png" % [phase, side_count]))
	main.queue_free()
	await process_frame
	return true


# A patch of land, big enough for both blocks, well clear of where the match starts.
func _open_ground(main: Node, start: Vector2) -> Vector2:
	for radius in [3000.0, 4000.0, 5000.0, 2000.0]:
		for step in range(8):
			var spot: Vector2 = start + Vector2.from_angle(step * TAU / 8.0) * radius
			var clear := true
			for offset in [Vector2.ZERO, Vector2(-150, -300), Vector2(150, -300), Vector2(-150, 300), Vector2(150, 300), Vector2(0, -700), Vector2(0, 700)]:
				clear = clear and bool(main.extension.call("is_land_position", spot.x + offset.x, spot.y + offset.y))
			if clear:
				return spot
	return Vector2.INF
