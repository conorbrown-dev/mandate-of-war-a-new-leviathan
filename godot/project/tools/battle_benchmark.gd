extends SceneTree
## Rendered cost of a crowd of unit models, on the active graphics adapter.
## Needs a window (no --headless) and MANDATE_DEBUG_BRIDGE=1, to place the crowd.
## It says nothing about simulation scale.
##   MANDATE_DEBUG_BRIDGE=1 godot --path godot/project --resolution 1920x1080 --script res://tools/battle_benchmark.gd
## RTS_BATTLE_UNITS lists the unit counts (default "200,400,800").
## RTS_BATTLE_DISTANCES lists the camera distances in metres.
## RTS_BATTLE_SCREENSHOTS names a folder to save one picture per view.
## It stops with an error if the window is not being drawn (hidden, covered or
## the display asleep): those frame times say nothing about rendering.

const DISTANCES := [120.0, 420.0, 590.0, 1500.0]
const SETTLE_FRAMES := 60
const SAMPLE_FRAMES := 180
const SPACING := 12.0
# Ground vehicles, picked by what their model is.
const WANTED := ["mbt", "truck", "engineering", "artillery", "anti_air", "missile", "swarm_tank", "assault"]


func _init() -> void:
	call_deferred("_run")


func _run() -> void:
	DisplayServer.window_set_vsync_mode(DisplayServer.VSYNC_DISABLED)
	Engine.max_fps = 0
	var main: Node = load("res://main.tscn").instantiate()
	root.add_child(main)
	await process_frame
	main._on_start_skirmish_pressed()
	var started := Time.get_ticks_msec()
	while not main.match_started or main.terrain_vegetation == null or main.terrain_vegetation.building:
		await process_frame
		if Time.get_ticks_msec() - started > 240000:
			print("BATTLE_BENCHMARK_ERROR the match did not finish loading")
			quit(1)
			return
	var types: Array[int] = []
	for unit_type in range(64):
		var visual_id := String(main.extension.call("get_unit_visual_id", unit_type))
		if WANTED.any(func(word: String): return visual_id.contains(word)):
			types.append(unit_type)
	if types.is_empty():
		print("BATTLE_BENCHMARK_ERROR no ground vehicle types found")
		quit(1)
		return
	var counts := OS.get_environment("RTS_BATTLE_UNITS")
	var centre := Vector2(main.camera_target.x, main.camera_target.z)
	var ids := PackedInt32Array()
	var viewport_rid := root.get_viewport_rid()
	RenderingServer.viewport_set_measure_render_time(viewport_rid, true)
	for wanted_count in (counts if not counts.is_empty() else "200,400,800").split(","):
		var target := int(wanted_count)
		var columns := 40
		while ids.size() < target:
			var index := ids.size()
			var world := centre + Vector2((index % columns - columns * 0.5) * SPACING, (index / columns - 10) * SPACING)
			var entity_id: int = main.extension.call("create_unit_with_type", world.x, world.y, types[index % types.size()], 0)
			if entity_id < 0:
				print("BATTLE_BENCHMARK_ERROR could not create unit %d" % index)
				quit(1)
				return
			ids.append(entity_id)
		var distances: Array = DISTANCES
		if not OS.get_environment("RTS_BATTLE_DISTANCES").is_empty():
			distances = Array(OS.get_environment("RTS_BATTLE_DISTANCES").split_floats(","))
		for distance in distances:
			main.target_camera_distance = distance
			main.camera_distance = distance
			for _frame in range(SETTLE_FRAMES):
				await process_frame
			await _sample(main, target, distance, viewport_rid)
	quit(0)


func _sample(main: Node, units: int, distance: float, viewport_rid: RID) -> void:
	var cpu_ms := 0.0
	var process_ms := 0.0
	var times := PackedFloat32Array()
	var last := Time.get_ticks_usec()
	var drawn := Engine.get_frames_drawn()
	for _index in range(SAMPLE_FRAMES):
		await process_frame
		var now := Time.get_ticks_usec()
		times.append(float(now - last) / 1000.0)
		last = now
		cpu_ms += RenderingServer.viewport_get_measured_render_time_cpu(viewport_rid)
		# Scripts and other per-frame work, apart from drawing.
		process_ms += Performance.get_monitor(Performance.TIME_PROCESS) * 1000.0
	drawn = Engine.get_frames_drawn() - drawn
	if drawn < SAMPLE_FRAMES * 0.9:
		print("BATTLE_BENCHMARK_ERROR only %d of %d frames were drawn at %d units, %d m" % [drawn, SAMPLE_FRAMES, units, int(distance)])
		quit(1)
		return
	var total := 0.0
	for value in times:
		total += value
	times.sort()
	var viewport := root.get_viewport()
	print("BATTLE_BENCHMARK units=%d presented=%d distance=%d fps=%.1f p95_ms=%.2f render_cpu_ms=%.2f process_ms=%.2f draws=%d primitives=%d" % [
		units, main.prototype_visual_views.size(), int(distance), 1000.0 * SAMPLE_FRAMES / total,
		times[int(SAMPLE_FRAMES * 0.95)], cpu_ms / SAMPLE_FRAMES, process_ms / SAMPLE_FRAMES,
		viewport.get_render_info(Viewport.RENDER_INFO_TYPE_VISIBLE, Viewport.RENDER_INFO_DRAW_CALLS_IN_FRAME),
		viewport.get_render_info(Viewport.RENDER_INFO_TYPE_VISIBLE, Viewport.RENDER_INFO_PRIMITIVES_IN_FRAME)])
	var folder := OS.get_environment("RTS_BATTLE_SCREENSHOTS")
	if not folder.is_empty():
		root.get_texture().get_image().save_png(folder.path_join("%d_%d.png" % [units, int(distance)]))
