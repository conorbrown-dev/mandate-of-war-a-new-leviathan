extends SceneTree
## Per-unit frame cost outside the models: work that is only repeated when
## something changed, with what the player sees (and fog of war) unchanged.

const Renderer := preload("res://range_envelope_renderer.gd")
const HeightMap := preload("res://height_map.gd")

var checks := 0
var failures := 0


func check(condition: bool, message: String) -> void:
	checks += 1
	if not condition:
		failures += 1
		push_error("VALIDATION FAIL: " + message)


# A work counter, read by name so a missing one is a failed check, not a script
# that does not load. Missing reads differ every time, so "unchanged" fails too.
var _missing := 0
func _count(object: Object, counter: String) -> int:
	var value: Variant = object.get(counter)
	if value == null:
		_missing += 1000000
		return _missing
	return int(value)


func _shown_markers(overlay: Control) -> Array:
	return overlay.call("visible_unit_markers") if overlay.has_method("visible_unit_markers") else []


func _initialize() -> void:
	_run.call_deferred()


# The merged outline worked out the slow way: every circle against every other,
# keeping the middle of each drawn piece's angle range that no circle covers.
func _length_outside(hexes: Array) -> float:
	var total := 0.0
	const STEPS := 1440
	for index in range(hexes.size()):
		var radius := float(hexes[index].radius)
		for step in range(STEPS):
			var point: Vector2 = (hexes[index].center as Vector2) + Vector2.from_angle(TAU * (step + 0.5) / STEPS) * radius
			var inside := false
			for other in range(hexes.size()):
				if other != index and Renderer.inside_hex(point, hexes[other]):
					inside = true
					break
			if not inside:
				total += TAU * radius / STEPS
	return total


func _length(pieces: PackedVector2Array) -> float:
	var total := 0.0
	for index in range(0, pieces.size() - 1, 2):
		total += pieces[index].distance_to(pieces[index + 1])
	return total


func _test_envelope_merge() -> void:
	var random := RandomNumberGenerator.new()
	random.seed = 7
	for trial in range(6):
		var hexes: Array = []
		for index in range(24):
			hexes.append({"center": Vector2(random.randf_range(0, 600), random.randf_range(0, 600)),
				"radius": random.randf_range(60, 180)})
		var drawn := _length(Renderer.merged_outline(hexes))
		var expected := _length_outside(hexes)
		check(absf(drawn - expected) < expected * 0.01, "trial %d draws the uncovered outline (%.0f m, expected %.0f m)" % [trial, drawn, expected])
	var crowd: Array = []
	for row in range(20):
		for column in range(20):
			crowd.append({"center": Vector2(column * 12.0, row * 12.0), "radius": 400.0})
	var pieces := Renderer.merged_outline(crowd)
	var all_pairs := crowd.size() * (crowd.size() - 1)
	var compared := _count(Renderer as Object, "coverage_tests")
	check(not pieces.is_empty() and compared < all_pairs / 4,
		"a crowd of 400 is merged without comparing every pair (%d of %d)" % [compared, all_pairs])


func _redraw(view: Node3D) -> void:
	view.strategic_icon_overlay.queue_redraw()
	await process_frame
	await process_frame


func _test_in_game() -> void:
	var view: Node3D = load("res://main.tscn").instantiate()
	root.add_child(view)
	await process_frame
	view._on_start_skirmish_pressed()
	view.set_process(false)
	var extension: Object = view.extension
	extension.call("skirmish_set_ai_enabled", false)
	var overlay: Control = view.strategic_icon_overlay
	var at := Vector2(-12500.0, 1000.0)
	var friends: Array[int] = []
	for index in range(6):
		friends.append(int(extension.call("create_unit_with_type", at.x + index * 20.0, at.y, 0, 0)))
	var enemy := int(extension.call("create_unit_with_type", at.x + 40.0, at.y + 40.0, 0, 1))
	view._sync_new_entities(3)
	check(friends.filter(func(id: int): return view.entity_to_instance.has(id)).size() <= 3, "a frame builds only so many new views")
	view._sync_new_entities(3)
	view._sync_new_entities(3)
	check(view.entity_to_instance.has(enemy) and friends.all(func(id: int): return view.entity_to_instance.has(id)), "the rest follow in later frames")
	for _tick in range(20):
		extension.call("update_simulation", 50.0)
	view.camera_distance = 1300.0
	view.target_camera_distance = 1300.0
	view.camera_target = Vector3(at.x + 50.0, view._terrain_height_at(at.x, at.y), at.y + 20.0)
	view._update_camera(1.0)
	view._sync_unit_transforms()
	view._sync_vision()
	view._sync_unit_transforms()
	await _redraw(view)

	# Standing units: no terrain sampling and no marker redraws.
	var vertices: int = _count(view, "terrain_vertex_computations")
	var grounds: int = _count(view, "unit_ground_computations")
	var marker_draws: int = _count(overlay, "unit_marker_draws")
	check(vertices > 0 and grounds >= friends.size() and marker_draws >= friends.size(), "the first frame samples the ground and draws the markers")
	for _frame in range(5):
		view._sync_unit_transforms()
		await _redraw(view)
	check(_count(view, "unit_ground_computations") == grounds, "standing units are not re-sampled (%d more)" % (_count(view, "unit_ground_computations") - grounds))
	# Asked with no frame in between: other work may sample new ground then.
	view._terrain_height_at(at.x, at.y)
	vertices = _count(view, "terrain_vertex_computations")
	for _repeat in range(100):
		view._terrain_height_at(at.x, at.y)
	check(_count(view, "terrain_vertex_computations") == vertices, "a terrain vertex is computed once (%d more)" % (_count(view, "terrain_vertex_computations") - vertices))
	check(_count(overlay, "unit_marker_draws") == marker_draws, "standing markers are not redrawn (%d more)" % (_count(overlay, "unit_marker_draws") - marker_draws))

	# Panning moves the markers to where the unit now projects.
	view.camera_target += Vector3(25.0, 0.0, 10.0)
	view._update_camera(1.0)
	await _redraw(view)
	var markers: Variant = overlay.get("_unit_markers")
	var marker: Node2D = markers.get(friends[0]) if markers != null else null
	var expected: Vector2 = overlay.marker_placement(friends[0], view.camera).anchor
	check(marker != null and marker.visible and marker.position.distance_to(expected) < 0.01, "a marker follows its unit when the camera pans")

	# The cached heights match the height map, and follow a terrain change.
	var vertex: float = view._terrain_vertex_height(10, 20)
	var world_x: float = (10.0 / (view.TERRAIN_SAMPLE_WIDTH - 1) - 0.5) * view.terrain_world_width
	var world_z: float = (20.0 / (view.TERRAIN_SAMPLE_HEIGHT - 1) - 0.5) * view.terrain_world_height
	var index: int = 20 * view.TERRAIN_SAMPLE_WIDTH + 10
	check(absf(vertex - HeightMap.presentation_height(view.terrain_heights[index], world_x, view.terrain_world_width, world_z)) < 0.001, "a cached vertex height is the height map's")
	var before: float = view.prototype_visual_views[friends[0]].global_position.y
	var raised: PackedFloat32Array = view.terrain_heights.duplicate()
	for sample in range(raised.size()):
		raised[sample] = maxf(raised[sample], 0.0) + 50.0
	view.terrain_heights = raised
	view._sync_unit_transforms()
	var after: float = view.prototype_visual_views[friends[0]].global_position.y
	check(after > before + 1.0, "a unit standing still follows the ground when terrain changes (%.1f to %.1f)" % [before, after])

	# Fog of war: an enemy's marker exists on screen only while it is in sight.
	await _redraw(view)
	check(view.seen_enemy_ids.has(enemy) and _shown_markers(overlay).has(enemy), "a seen enemy has a marker")
	view.seen_enemy_ids.erase(enemy)
	await _redraw(view)
	check(not _shown_markers(overlay).has(enemy), "its marker goes as soon as it is out of sight")
	check(_shown_markers(overlay).has(friends[0]), "own markers stay")
	view.seen_enemy_ids[enemy] = true
	await _redraw(view)
	check(_shown_markers(overlay).has(enemy), "and returns when it is seen again")
	view.camera_distance = 200.0
	view.target_camera_distance = 200.0
	view._update_camera(1.0)
	await _redraw(view)
	check(_shown_markers(overlay).is_empty(), "no unit markers below the strategic zoom")
	view.queue_free()
	await process_frame


func _run() -> void:
	_test_envelope_merge()
	await _test_in_game()
	print("UNIT_OVERLAY_COST checks=%d failures=%d" % [checks, failures])
	quit(1 if failures > 0 else 0)
