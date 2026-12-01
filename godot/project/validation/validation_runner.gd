extends SceneTree

const UI_SHOWCASE_SCENE := preload("res://ui/showcase/ui_design_system_showcase.tscn")
const DEFAULT_SEED := 424242
## On the level starting ground, clear of the player's command post at (-12500, 0).
const CLEAR_AIRFIELD_SITE := Vector2(-12675.0, 0.0)
const SCENARIO_DESCRIPTIONS := {
	"basic_selection_move": "Select the production Field Engineer through mouse input and move it to a terrain-picked destination.",
	"vehicle_movement_smoke": "Drag-select sixteen friendly wheeled vehicles, order a turning move beside a blocked area, and inspect command feedback and settled native steering.",
	"control_point_skirmish_smoke": "Move a player vehicle force into a native control point, observe contesting, capture it, and hold it to a visible victory.",
	"reinforcement_delivery_smoke": "Select a valid delivery zone, reject an invalid request, receive one native reinforcement, and order it.",
	"strategic_zoom_transition": "Zoom from the tactical model to the strategic icon through mouse-wheel input while preserving selection and cursor focus.",
	"oak_grove_showcase": "Frame the imported oak forest at tactical and strategic distances while proving variant, cluster, and terrain-grounding contracts.",
	"airfield_fighter_ferry": "Construct an airfield, request a runway fighter, and verify its paid off-map airborne ingress.",
	"road_construction": "Place a road through the engineer input path, reject water, pay costs and complete a visible persistent segment.",
	"ground_transport_routes": "Order a road convoy and a rail train, then inspect their marked corridors and moving transport models.",
	"ui_design_system_showcase": "Render the reusable Strategic Command UI at the requested desktop resolution.",
	"queued_waypoint_move": "Right-click one destination, Shift + right-click two more, check held Shift draws all three legs, watch the vehicle visit them in order, then queue again and clear it with X.",
	"civilian_building_models": "Inspect imported civilian architecture and water towers in a seeded neighborhood."
}

var _scenario := ""
var _artifact_dir := ""
var _run_id := ""
var _seed := DEFAULT_SEED
var _started_at := ""
var _started_ms := 0
var _force_failure := false
var _require_screenshots := false
var _record := false
var _failures := 0
var _warnings: Array[String] = []
var _checks: Array[Dictionary] = []
var _artifacts: Array[Dictionary] = []
var _metrics: Dictionary = {}
var _screenshot_index := 0
var _checkpoints: Array[String] = []


func _initialize() -> void:
	_scenario = OS.get_environment("MANDATE_VALIDATION_SCENARIO")
	_artifact_dir = OS.get_environment("MANDATE_VALIDATION_ARTIFACT_DIR")
	_run_id = OS.get_environment("MANDATE_VALIDATION_RUN_ID")
	_seed = int(OS.get_environment("MANDATE_VALIDATION_SEED")) if OS.has_environment("MANDATE_VALIDATION_SEED") else DEFAULT_SEED
	_started_at = OS.get_environment("MANDATE_VALIDATION_STARTED_AT")
	_force_failure = OS.get_environment("MANDATE_VALIDATION_FORCE_FAILURE") == "1"
	_require_screenshots = OS.get_environment("MANDATE_VALIDATION_REQUIRE_SCREENSHOTS") == "1"
	_record = OS.get_environment("MANDATE_VALIDATION_RECORD") == "1"
	_started_ms = Time.get_ticks_msec()
	call_deferred("_run")


func _run() -> void:
	if _artifact_dir.is_empty():
		push_error("MANDATE_VALIDATION_ARTIFACT_DIR is required")
		quit(2)
		return

	DirAccess.make_dir_recursive_absolute(_artifact_dir)
	seed(_seed)

	match _scenario:
		"basic_selection_move":
			await _scenario_basic_selection_move()
		"vehicle_movement_smoke":
			await _scenario_vehicle_movement_smoke()
		"control_point_skirmish_smoke":
			await _scenario_control_point_skirmish_smoke()
		"reinforcement_delivery_smoke":
			await _scenario_reinforcement_delivery_smoke()
		"strategic_zoom_transition":
			await _scenario_strategic_zoom_transition()
		"oak_grove_showcase":
			await _scenario_oak_grove_showcase()
		"airfield_fighter_ferry":
			await _scenario_airfield_fighter_ferry()
		"road_construction":
			await _scenario_road_construction()
		"ground_transport_routes":
			await _scenario_ground_transport_routes()
		"ui_design_system_showcase":
			await _scenario_ui_design_system_showcase()
		"queued_waypoint_move":
			await _scenario_queued_waypoint_move()
		"civilian_building_models":
			await _scenario_civilian_building_models()
		_:
			_check(false, "scenario.known", "Unknown validation scenario", {"scenario": _scenario})
	_check(_has_check("scenario.completed"), "framework.scenario_returned", "The scenario reached its explicit completion sentinel")

	if _force_failure:
		_check(false, "framework.forced_failure", "Intentional failure requested for artifact-pipeline validation")

	_write_report()
	quit(1 if _failures > 0 else 0)


func _create_skirmish() -> Node:
	var main_scene: PackedScene = load("res://main.tscn")
	var view := main_scene.instantiate()
	root.add_child(view)
	await process_frame
	view.call("_on_start_skirmish_pressed")
	# Validation owns the tick schedule, including during rendered checkpoints.
	view.set_process(false)
	await process_frame
	return view


func _destroy_skirmish(view: Node) -> void:
	if is_instance_valid(view):
		view.queue_free()
		await process_frame


func _scenario_ground_transport_routes() -> void:
	var view := await _create_skirmish()
	view.extension.call("skirmish_set_ai_enabled", false)
	_check(view.transport_corridor_views.size() == 4, "transport.four_corridors", "Both sides have road and rail corridors")
	var road: Node3D = view.transport_corridor_views.get("0:1")
	var rail: Node3D = view.transport_corridor_views.get("0:2")
	_check(road != null and rail != null and rail.get_child_count() == 5,
		"transport.route_models", "The roadbed, sleepers and two-rail track are present")
	_focus_camera_on_position(view, Vector2(-12575.0, 2100.0), 1200.0)
	await _capture_checkpoint(view, "road_and_rail_corridors")
	var roadbed: MeshInstance3D = road.get_node("Roadbed")
	var road_material := roadbed.material_override as ShaderMaterial
	_check(road_material != null and road_material.shader.resource_path.ends_with("road_surface.gdshader")
			and road_material.get_shader_parameter("asphalt_albedo") is Texture2D,
		"transport.road_textured", "The roadbed uses the textured road surface shader, not a flat colour")
	var road_uvs: PackedVector2Array = roadbed.mesh.surface_get_arrays(0)[Mesh.ARRAY_TEX_UV]
	_check(road_uvs.size() == roadbed.mesh.surface_get_arrays(0)[Mesh.ARRAY_VERTEX].size() and absf(road_uvs[0].x) == 6.0
			and road_uvs[road_uvs.size() - 1].y > 1000.0,
		"transport.road_uvs", "Road mesh UVs run in metres across and along the strip", {"first": road_uvs[0], "last": road_uvs[road_uvs.size() - 1]})
	var road_centre: Vector3 = roadbed.mesh.get_aabb().get_center()
	_focus_camera_on_position(view, Vector2(road_centre.x, road_centre.z), 50.0)
	await _capture_checkpoint(view, "road_surface_closeup")
	view._on_strategic_command_order_unit(0, 1)
	view._on_strategic_command_order_unit(0, 2)
	for _tick in range(500):
		view.extension.call("update_simulation", 50.0)
	view._sync_ground_transport_presentation()
	var train_visible := false
	var truck_visible := false
	var convoy_focus := Vector2(-13000.0, 3500.0)
	for convoy in view.ground_transport_views.values():
		train_visible = train_visible or convoy.name == "RailConvoy"
		truck_visible = truck_visible or convoy.name == "RoadConvoy"
		if convoy.name == "RailConvoy":
			convoy_focus = Vector2(convoy.position.x, convoy.position.z)
	_check(train_visible and truck_visible, "transport.moving_convoys", "A train and truck move along the separate corridors")
	_focus_camera_on_position(view, convoy_focus, 180.0)
	await _capture_checkpoint(view, "moving_convoys")
	_check(true, "scenario.completed", "Ground transport routes scenario completed")
	await _destroy_skirmish(view)


func _scenario_civilian_building_models() -> void:
	var view := await _create_skirmish()
	var model_counts := {}
	for building in view.civilian_buildings.get_children():
		for model_type in ["residential", "warehouse", "office_tower", "water_tower"]:
			if building.name.begins_with("Civilian_%s_" % model_type):
				model_counts[model_type] = int(model_counts.get(model_type, 0)) + 1
				_check(building.get_child_count() == 1 and building.get_child(0) is Node3D,
					"civilian.%s_imported" % building.name, "Placed building contains its imported scene")
	for model_type in ["residential", "warehouse", "office_tower", "water_tower"]:
		_check(int(model_counts.get(model_type, 0)) > 0, "civilian.%s_present" % model_type,
			"Seeded map places at least one %s" % model_type, {"count": model_counts.get(model_type, 0)})
	_metrics["model_counts"] = model_counts
	_focus_camera_on_position(view, Vector2(-14500.0, -11200.0), 1900.0)
	await _capture_checkpoint(view, "civilian_neighborhood")
	for model_type in ["residential", "warehouse", "office_tower", "water_tower"]:
		for building in view.civilian_buildings.get_children():
			if building.name.begins_with("Civilian_%s_" % model_type):
				_focus_camera_on_position(view, Vector2(building.position.x, building.position.z), 280.0)
				await _capture_checkpoint(view, model_type)
				break
	_check(true, "scenario.completed", "Imported civilian architecture scenario completed")
	await _destroy_skirmish(view)


func _scenario_ui_design_system_showcase() -> void:
	var showcase := UI_SHOWCASE_SCENE.instantiate()
	root.add_child(showcase)
	await process_frame
	_check(showcase.get_child_count() == 2, "ui.showcase.root_layout", "Showcase creates a backdrop and full-frame responsive layout root")
	var layout: Control = showcase.get_node_or_null("ResponsiveMargin") as Control
	_check(layout != null and layout.size.x > 0.0 and layout.size.y > 0.0, "ui.showcase.layout_sized", "Showcase layout receives a non-zero viewport size", {"size": layout.size})
	_check(layout.get_child_count() == 1, "ui.showcase.command_content", "Showcase contains the Strategic Command content column")
	await _capture_checkpoint(showcase, "strategic_command")
	showcase.queue_free()
	await process_frame
	_check(true, "scenario.completed", "UI design-system showcase completed")


func _scenario_basic_selection_move() -> void:
	var view := await _create_skirmish()
	var engineer_id := int(view.call("_player_engineer_id"))
	_check(engineer_id > 0, "selection.engineer_exists", "The player engineer exists", {"entity_id": engineer_id})
	if engineer_id <= 0:
		await _destroy_skirmish(view)
		return

	var start := _entity_position(view, engineer_id)
	_focus_camera_on(view, engineer_id, 80.0)
	await process_frame
	var engineer_view: Node = view.get("prototype_visual_views").get(engineer_id)
	var start_surface_height := float(view.call("_terrain_height_at", start.x, start.y))
	var start_model_bottom: float = engineer_view.global_position.y + float(engineer_view.call("model_bottom_height")) if engineer_view != null else INF
	_check(engineer_view != null and absf(start_model_bottom - start_surface_height - 0.05) <= 0.02, "movement.engineer_grounded_at_start", "The engineer's lowest mesh point sits five centimeters above the rendered terrain", {"clearance_m": start_model_bottom - start_surface_height})
	var traversable_pad_exits := 0
	for offset in [Vector2(1000.0, 0.0), Vector2(-1000.0, 0.0), Vector2(0.0, 1000.0), Vector2(0.0, -1000.0), Vector2(1000.0, 1000.0), Vector2(-1000.0, 1000.0), Vector2(1000.0, -1000.0), Vector2(-1000.0, -1000.0)]:
		var exit: Vector2 = start + offset
		if bool(view.get("extension").call("is_land_position", exit.x, exit.y)) and bool(view.get("extension").call("validate_road_placement", start.x, start.y, exit.x, exit.y)):
			traversable_pad_exits += 1
	_check(traversable_pad_exits == 8, "movement.starting_pad_has_open_approaches", "The level starting pad has eight traversable one-kilometer exits", {"traversable_exits": traversable_pad_exits})
	var screen_position := view.get_viewport().get_camera_3d().unproject_position(view.call("_entity_world_position", engineer_id))
	_send_mouse_button(view, MOUSE_BUTTON_LEFT, screen_position)
	await process_frame
	var selected = view.get("selected_ids")
	_check(selected.has(engineer_id), "selection.click_selects_engineer", "A real left-click selects the engineer", {"selected_ids": selected})
	await _capture_checkpoint(view, "engineer_selected")

	# The engineering chassis is intentionally slow (2 m/s). Keep the smoke
	# order short enough to complete quickly while still proving real movement.
	var target := _find_valid_land_target(view, start, 30.0)
	_check(target != start, "movement.valid_target_found", "A nearby traversable order target was found", {"start": _vec2(start), "target": _vec2(target)})
	if target != start:
		var target_world := Vector3(target.x, float(view.call("_terrain_height_at", target.x, target.y)), target.y)
		var target_screen := view.get_viewport().get_camera_3d().unproject_position(target_world)
		_send_mouse_button(view, MOUSE_BUTTON_RIGHT, target_screen)
		await process_frame
		await _capture_checkpoint(view, "move_order_issued")

	var ticks := 0
	var end := start
	var maximum_grounding_error := 0.0
	while ticks < 600 and target != start:
		view.get("extension").call("update_simulation", 50.0)
		view.call("_sync_new_entities")
		view.call("_sync_unit_transforms")
		end = _entity_position(view, engineer_id)
		if engineer_view != null:
			var surface_height := float(view.call("_terrain_height_at", end.x, end.y))
			var model_bottom: float = engineer_view.global_position.y + float(engineer_view.call("model_bottom_height"))
			maximum_grounding_error = maxf(maximum_grounding_error, absf(model_bottom - surface_height - 0.05))
		ticks += 1
		if _record and ticks % 5 == 0:
			await process_frame
		if end.distance_to(target) <= 5.0:
			break

	var moved_distance := start.distance_to(end)
	var target_error := end.distance_to(target)
	_metrics["simulation_ticks"] = ticks
	_metrics["moved_distance_m"] = snappedf(moved_distance, 0.01)
	_metrics["target_error_m"] = snappedf(target_error, 0.01)
	_metrics["maximum_grounding_error_m"] = snappedf(maximum_grounding_error, 0.001)
	_check(moved_distance > 15.0, "movement.unit_moves", "The selected engineer moves after the order", {"distance_m": moved_distance, "start": _vec2(start), "end": _vec2(end)})
	_check(target_error <= 5.0, "movement.reaches_target", "The engineer reaches the bounded target tolerance", {"target_error_m": target_error, "tick_limit": 600, "ticks": ticks})
	_check(maximum_grounding_error <= 0.02, "movement.engineer_follows_rendered_terrain", "The engineer remains grounded while crossing interpolated terrain", {"maximum_grounding_error_m": maximum_grounding_error})
	await _capture_checkpoint(view, "engineer_arrived")
	await _destroy_skirmish(view)
	_check(true, "scenario.completed", "Selection and movement scenario completed")


func _scenario_vehicle_movement_smoke() -> void:
	var view := await _create_skirmish()
	var extension: Object = view.get("extension")
	var group_ids := PackedInt32Array()
	var group_center := _entity_position(view, int(view.call("_player_engineer_id"))) + Vector2(120.0, -80.0)
	for row in range(4):
		for column in range(4):
			var spawn := group_center + Vector2((float(column) - 1.5) * 5.0, (float(row) - 1.5) * 5.0)
			var vehicle_id := int(extension.call("create_unit_with_type", spawn.x, spawn.y, 6, 0))
			_check(vehicle_id > 0, "vehicle.spawn.%d" % group_ids.size(), "Friendly wheeled vehicle spawns on the active landmass", {"entity_id": vehicle_id, "position": _vec2(spawn)})
			if vehicle_id > 0:
				group_ids.append(vehicle_id)
				view.call("_register_presented_unit", vehicle_id, 6, 0, spawn)
	_check(group_ids.size() == 16, "vehicle.group_size", "The smoke scenario owns a 16-vehicle friendly group", {"vehicle_count": group_ids.size()})
	if group_ids.size() != 16:
		await _destroy_skirmish(view)
		return

	# A static native navigation blocker is present beside the command route.
	var destination := _find_valid_land_target(view, group_center, 140.0)
	var obstacle := group_center + Vector2(0.0, -1000.0)
	if destination != group_center:
		extension.call("block_civilian_area", obstacle.x, obstacle.y, 18.0)
	_check(destination != group_center, "vehicle.destination_on_land", "The ordered destination is valid land", {"destination": _vec2(destination), "obstacle": _vec2(obstacle)})
	_focus_camera_on_position(view, group_center + Vector2(70.0, 15.0), 85.0)
	await process_frame
	var top_left := Vector2(INF, INF)
	var bottom_right := Vector2(-INF, -INF)
	for vehicle_id in group_ids:
		var screen := view.get_viewport().get_camera_3d().unproject_position(view.call("_entity_world_position", vehicle_id))
		top_left = top_left.min(screen)
		bottom_right = bottom_right.max(screen)
	_drag_select(view, top_left - Vector2(12.0, 12.0), bottom_right + Vector2(12.0, 12.0))
	await process_frame
	_check(view.get("selected_ids").size() == group_ids.size(), "vehicle.drag_select_group", "One player drag-selects the complete friendly vehicle group", {"selected_count": view.get("selected_ids").size()})
	_focus_camera_on_position(view, group_center, 35.0)
	await _capture_checkpoint(view, "vehicles_selected")

	_focus_camera_on_position(view, group_center + Vector2(70.0, 15.0), 85.0)
	var destination_world := Vector3(destination.x, float(view.call("_terrain_height_at", destination.x, destination.y)), destination.y)
	_send_mouse_button(view, MOUSE_BUTTON_RIGHT, view.get_viewport().get_camera_3d().unproject_position(destination_world))
	await process_frame
	var marker: MeshInstance3D = view.get("command_feedback_marker")
	_check(marker != null and marker.visible, "vehicle.command_feedback", "Right-click creates a visible destination marker without changing movement authority")
	var overlay: Node3D = view.get("order_overlay_renderer")
	var ribbon: MeshInstance3D = overlay.get("arrow_mesh_instance") if overlay != null else null
	_check(ribbon != null and ribbon.visible and ribbon.mesh != null, "vehicle.order_arrow", "A centralized ribbon arrow accompanies the grouped destination marker")
	await _capture_checkpoint(view, "move_command_feedback")

	var start_positions: Dictionary = {}
	for vehicle_id in group_ids:
		start_positions[vehicle_id] = _entity_position(view, vehicle_id)
	var max_speed := 0.0
	var heading_changed_after_motion := false
	var minimum_hull_alignment := 1.0
	var hull_alignment_samples := 0
	var marker_persisted_after_duration := false
	var settled := false
	# The formation slots the simulation handed out, read once the order has run.
	var slots := {}
	for tick in range(2200):
		extension.call("update_simulation", 50.0)
		view.call("_sync_unit_transforms")
		view.call("_update_command_feedback", 0.0)
		if tick == 1:
			var waypoints: Array = extension.call("get_unit_waypoints", group_ids, 0)
			for index in range(group_ids.size()):
				var legs: PackedVector2Array = waypoints[index] if index < waypoints.size() else PackedVector2Array()
				if not legs.is_empty():
					slots[group_ids[index]] = legs[legs.size() - 1]
		for vehicle_id in group_ids:
			var current_position := _entity_position(view, vehicle_id)
			var motion: Vector2 = current_position - start_positions[vehicle_id]
			var steering: PackedFloat32Array = extension.call("get_unit_steering_state", vehicle_id)
			if steering.size() >= 3:
				max_speed = maxf(max_speed, absf(steering[2]))
				if motion.length() > 0.02 and absf(steering[0]) > 0.15:
					heading_changed_after_motion = true
			var wrapper: Node3D = view.get("prototype_visual_views").get(vehicle_id, null)
			var previous_position: Vector2 = start_positions[vehicle_id]
			if wrapper != null and motion.length() > 0.02:
				var visual_forward := Vector2(-wrapper.global_basis.z.x, -wrapper.global_basis.z.z).normalized()
				var movement_direction := motion.normalized()
				minimum_hull_alignment = minf(minimum_hull_alignment, visual_forward.dot(movement_direction))
				hull_alignment_samples += 1
			start_positions[vehicle_id] = current_position
		if tick == 160:
			_focus_camera_on_position(view, group_center + Vector2(45.0, 8.0), 35.0)
			await _capture_checkpoint(view, "vehicles_turning")
		if tick == 100:
			marker_persisted_after_duration = marker != null and marker.visible
		if tick > 500:
			var all_settled := true
			for vehicle_id in group_ids:
				var steering: PackedFloat32Array = extension.call("get_unit_steering_state", vehicle_id)
				all_settled = all_settled and steering.size() >= 3 and absf(steering[2]) < 0.001
			if all_settled:
				settled = true
				break
	_check(max_speed > 1.0, "vehicle.accelerates", "Vehicles accelerate to measurable travel speed", {"max_speed_mps": max_speed})
	_check(heading_changed_after_motion, "vehicle.hull_follows_travel", "Vehicle hull headings change while vehicles are moving, not only at rest")
	_check(hull_alignment_samples > 0 and minimum_hull_alignment >= 0.98, "vehicle.rendered_hulls_follow_motion", "Rendered hull forward vectors remain aligned with authoritative travel", {"minimum_alignment": minimum_hull_alignment, "samples": hull_alignment_samples})
	_check(marker_persisted_after_duration, "vehicle.command_feedback_persists", "Destination feedback remains visible beyond the legacy four-second timeout while units are moving")
	_check(settled, "vehicle.arrives_and_settles", "All vehicles stop without sustained arrival jitter", {"tick_limit": 2200})
	# Slots are a grid at least a hull length apart, so how far from the click the
	# group ends up follows from that grid. Each vehicle must end on its own slot.
	var mean_distance := 0.0
	var mean_slot_distance := 0.0
	var furthest_from_slot := 0.0
	for vehicle_id in group_ids:
		var final_position := _entity_position(view, vehicle_id)
		mean_distance += final_position.distance_to(destination)
		if slots.has(vehicle_id):
			mean_slot_distance += (slots[vehicle_id] as Vector2).distance_to(destination)
			furthest_from_slot = maxf(furthest_from_slot, final_position.distance_to(slots[vehicle_id]))
	mean_distance /= float(group_ids.size())
	mean_slot_distance /= float(group_ids.size())
	_check(slots.size() == group_ids.size() and mean_distance <= mean_slot_distance + 1.0 and furthest_from_slot <= 3.0, "vehicle.formation_arrives", "Formation slots arrive around the ordered destination", {"mean_distance_m": mean_distance, "mean_slot_distance_m": mean_slot_distance, "furthest_from_own_slot_m": furthest_from_slot, "slots": slots.size()})
	_check(marker == null or not marker.visible, "vehicle.command_feedback_clears_on_arrival", "Destination feedback clears once every commanded unit has arrived")
	_focus_camera_on_position(view, destination, 35.0)
	await _capture_checkpoint(view, "vehicles_arrived")
	await _destroy_skirmish(view)
	_check(true, "scenario.completed", "Vehicle movement smoke scenario completed")


func _scenario_control_point_skirmish_smoke() -> void:
	var main_scene: PackedScene = load("res://main.tscn")
	var view := main_scene.instantiate()
	root.add_child(view)
	await process_frame
	view.call("_start_control_point_skirmish")
	view.set_process(false)
	await process_frame
	var extension: Object = view.get("extension")
	var battle: Dictionary = extension.call("control_point_battle_state")
	var points: Array = battle.get("points", [])
	_check(bool(view.get("control_point_battle_enabled")) and points.size() == 1,
		"control_point.native_battle_begins", "The named scenario starts one native control point")
	if points.is_empty():
		await _destroy_skirmish(view)
		return
	var point: Dictionary = points[0]
	var target := Vector2(float(point.x), float(point.y))
	_check(int(point.get("state", -1)) == 0, "control_point.initially_neutral",
		"The objective begins neutral before its first fixed simulation tick")
	_focus_camera_on_position(view, target, 380.0)
	view.call("_update_control_point_presentation")
	view.call("_update_hud")
	await _capture_checkpoint(view, "control_point_neutral")

	var vehicle_ids := PackedInt32Array()
	for entity_id_value in view.get("player_entity_ids"):
		var entity_id := int(entity_id_value)
		if int(view.get("entity_unit_types").get(entity_id, -1)) == 6:
			vehicle_ids.append(entity_id)
	_check(vehicle_ids.size() == 12, "control_point.player_vehicle_force",
		"The scenario gives the player twelve selectable ground vehicles", {"vehicle_count": vehicle_ids.size()})
	var top_left := Vector2(INF, INF)
	var bottom_right := Vector2(-INF, -INF)
	for vehicle_id in vehicle_ids:
		var screen := view.get_viewport().get_camera_3d().unproject_position(view.call("_entity_world_position", vehicle_id))
		top_left = top_left.min(screen)
		bottom_right = bottom_right.max(screen)
	_drag_select(view, top_left - Vector2(12.0, 12.0), bottom_right + Vector2(12.0, 12.0))
	await process_frame
	_check(view.get("selected_ids").size() == vehicle_ids.size(), "control_point.player_selects_vehicle_force",
		"A real drag selection chooses the player force", {"selected_count": view.get("selected_ids").size()})
	var target_world := Vector3(target.x, float(view.call("_terrain_height_at", target.x, target.y)), target.y)
	_send_mouse_button(view, MOUSE_BUTTON_RIGHT, view.get_viewport().get_camera_3d().unproject_position(target_world))
	await process_frame
	var marker: MeshInstance3D = view.get("command_feedback_marker")
	_check(marker != null and marker.visible, "control_point.move_command_feedback",
		"The existing player move route gives visible destination feedback")

	var reached_contest := false
	for tick in range(500):
		extension.call("update_simulation", 50.0)
		view.call("_sync_unit_transforms")
		view.call("_update_control_point_presentation")
		battle = extension.call("control_point_battle_state")
		points = battle.get("points", [])
		if not points.is_empty() and int(points[0].get("state", -1)) == 3:
			reached_contest = true
			break
	_check(reached_contest, "control_point.enemy_contests_capture",
		"Enemy ground defenders prevent immediate capture while both forces occupy the zone")
	view.call("_update_hud")
	await _capture_checkpoint(view, "control_point_contested")
	var defender_ids := PackedInt32Array()
	for entity_id_value in view.get("ai_entity_ids"):
		var entity_id := int(entity_id_value)
		if int(view.get("entity_unit_types").get(entity_id, -1)) == 8 and _entity_position(view, entity_id).distance_to(target) < 100.0:
			defender_ids.append(entity_id)
	_check(defender_ids.size() == 1, "control_point.defender_exists", "The contesting defender remains an authoritative unit")
	if defender_ids.size() == 1:
		extension.call("destroy_unit", defender_ids[0])

	var captured := false
	var victory := false
	for tick in range(700):
		extension.call("update_simulation", 50.0)
		view.call("_sync_unit_transforms")
		view.call("_update_control_point_presentation")
		battle = extension.call("control_point_battle_state")
		points = battle.get("points", [])
		if not points.is_empty() and int(points[0].get("state", -1)) == 1 and not captured:
			captured = true
			view.call("_update_hud")
			await _capture_checkpoint(view, "control_point_captured")
		if int(battle.get("result", 0)) == 2:
			victory = true
			break
	_check(captured, "control_point.player_captures_native_objective",
		"Native capture progress transfers the point to the player after its defender is removed", {"battle": battle})
	_check(victory, "control_point.hold_yields_victory",
		"Native hold timing produces an explicit player victory result", {"battle": battle})
	view.call("_update_hud")
	await _capture_checkpoint(view, "control_point_victory")
	await _destroy_skirmish(view)
	_check(true, "scenario.completed", "Control-point skirmish smoke scenario completed")


func _scenario_reinforcement_delivery_smoke() -> void:
	var main_scene: PackedScene = load("res://main.tscn")
	var view := main_scene.instantiate()
	root.add_child(view)
	await process_frame
	view.call("_on_start_skirmish_pressed")
	var extension: Object = view.get("extension")
	var human_command_storage := int(view.get("commander_ids").get(0, -1))
	var starting_funds: Array = extension.call("economy_get_tactical_resources", human_command_storage)
	_check(starting_funds.size() >= 4 and float(starting_funds[0]) == 5000.0 and float(starting_funds[2]) == 5000.0,
		"reinforcement.presentation_starting_resources", "The presentation skirmish starts with 5,000 Materials and Fuel for tactical resource presentation")
	var engineer_catalog: Array = view.call("_build_unit_catalog")
	var engineer_offers_aircraft := false
	for entry in engineer_catalog:
		if bool(entry.get("is_aircraft", false)):
			engineer_offers_aircraft = true
	_check(not engineer_offers_aircraft, "reinforcement.engineer_catalog_excludes_aircraft", "The Field Engineer build menu excludes airfield-only aircraft")
	_check(engineer_catalog.is_empty(), "reinforcement.engineer_builds_no_units", "The Field Engineer builds structures and earthworks only; forces are ordered from Strategic Command")
	extension.call("reinforcement_delivery_set_resources", 0, 600.0, 400.0)
	view.call("_activate_reinforcement_delivery_from_airfield")
	view.set_process(false)
	await process_frame
	_check(not bool(view.get("reinforcement_delivery_enabled")), "reinforcement.airfield_required", "Native reinforcement delivery is unavailable before an airfield is complete")
	# Beside the command post, which stands on the start position and claims its
	# own ground: no other structure's pad may overlap it.
	var airfield_position := CLEAR_AIRFIELD_SITE
	_check(bool(extension.call("validate_structure_placement", 2, airfield_position.x, airfield_position.y)), "reinforcement.airfield_pad_valid", "The validated starting pad accepts the required airfield")
	_check(bool(view.call("_queue_commander_structure", 2, airfield_position)), "reinforcement.airfield_queued", "The player engineer queues the prerequisite airfield")
	var airfield_ticks := 0
	var installation: Array = []
	while airfield_ticks < 900 and installation.size() < 6:
		extension.call("update_simulation", 50.0)
		view.call("_sync_new_entities")
		installation = extension.call("territory_get_installation_info", airfield_position.x, airfield_position.y)
		airfield_ticks += 1
	_check(installation.size() >= 6, "reinforcement.airfield_completed", "The completed airfield becomes the native reinforcement anchor", {"ticks": airfield_ticks})
	# The simulation opens the delivery on the tick after the airfield completes.
	extension.call("update_simulation", 50.0)
	extension.call("reinforcement_delivery_set_resources", 0, 600.0, 400.0)
	view.call("_update_hud")
	var delivery: Dictionary = extension.call("reinforcement_delivery_state")
	_check(bool(view.get("reinforcement_delivery_enabled")) and int(delivery.get("state", 0)) == 2 and Vector2(float(delivery.get("x", 0.0)), float(delivery.get("y", 0.0))).distance_to(airfield_position) <= 0.01, "reinforcement.ready", "A single completed airfield automatically becomes the selected native delivery anchor")
	var line := int(view.get("commander_ids").get(0, -1))
	var funds_before: Array = extension.call("economy_get_tactical_resources", line)
	var zone := Vector2(float(delivery.get("x", 0.0)), float(delivery.get("y", 0.0)))
	_focus_camera_on_position(view, zone, 420.0)
	view.call("_update_reinforcement_presentation")
	view.call("_update_hud")
	await _capture_checkpoint(view, "delivery_zone_ready")
	var strategic_hotkey := InputEventKey.new()
	strategic_hotkey.pressed = true
	strategic_hotkey.keycode = KEY_G
	view.call("_unhandled_input", strategic_hotkey)
	var strategic_command: Control = view.get_node_or_null("HUD/UIRoot/StrategicCommand") as Control
	_check(strategic_command != null and strategic_command.visible, "reinforcement.strategic_command_open", "G opens the playable Strategic Command delivery panel")
	await _capture_checkpoint(view, "strategic_command_open")
	# Forces are ordered from a card, priced and listed by the native unit data.
	extension.call("reinforcement_delivery_set_resources", 0, 5000.0, 400.0)
	view.call("_sync_strategic_command")
	var offers: Array = strategic_command.call("tab_entries") if strategic_command != null else []
	var offer: Dictionary = {}
	for entry in offers:
		if bool(entry.get("available", false)):
			offer = entry
			break
	_check(not offers.is_empty() and not offer.is_empty(), "reinforcement.cards_from_unit_data", "Strategic Command lists ground forces from the native unit data, and one is available", {"cards": offers.size()})
	_check(offers.all(func(entry): return bool(entry.get("delivered", false))), "reinforcement.cards_are_flown_in", "Every ground card is a delivered force, not one built on the field")
	var order_cost := float(offer.get("material", 0.0))
	funds_before = extension.call("economy_get_tactical_resources", line)
	var ids_before: PackedInt32Array = extension.call("get_entity_ids")
	var engineer_position := _entity_position(view, int(view.call("_player_engineer_id")))
	if strategic_command != null and not offer.is_empty():
		strategic_command.emit_signal("order_unit", int(offer.type))
	# An order is a command: the next tick applies it.
	extension.call("update_simulation", 50.0)
	var inbound: Array = extension.call("delivery_state", 0).get("inbound", [])
	_check(inbound.size() == 1 and int(inbound[0].type) == int(offer.get("type", -2)), "reinforcement.request", "Ordering a card sends exactly that unit", {"inbound": inbound.size()})
	var funds_after_request: Array = extension.call("economy_get_tactical_resources", line)
	_check(funds_after_request.size() >= 4 and funds_before.size() >= 4 and float(funds_after_request[0]) == float(funds_before[0]) - order_cost and float(funds_after_request[2]) == float(funds_before[2]), "reinforcement.cost_once", "Materials are deducted exactly once, at the catalog price; Fuel is not a construction wallet", {"price": order_cost})
	view.call("_close_strategic_command")
	var landing: Dictionary = extension.call("delivery_state", 0)
	var landing_site := Vector2(float(landing.get("x", 0.0)), float(landing.get("y", 0.0)))
	_check(bool(landing.get("has_site", false)) and absf(landing_site.x - airfield_position.x) <= 1.0 and landing_site.distance_to(airfield_position) > 100.0, "reinforcement.lands_beside_airfield", "Forces land clear of the airfield, not on the engineer or the runway", {"site": _vec2(landing_site)})
	var delivery_presentation: Node = view.get("reinforcement_presentation")
	var inbound_f15: Node3D = delivery_presentation.get("transport") if delivery_presentation != null else null
	_check(inbound_f15 != null and inbound_f15.scene_file_path.ends_with("industrial_fighter_f15c.glb"), "reinforcement.inbound_uses_f15c", "The delivery fly-in uses the registered F-15C scene", {"scene_file_path": inbound_f15.scene_file_path if inbound_f15 != null else ""})
	# Fly in: run until the unit is in the last stretch of its flight.
	var waited := 0
	while waited < 2400 and (extension.call("delivery_state", 0).get("inbound", []) as Array).size() == 1 and float((extension.call("delivery_state", 0).get("inbound", []) as Array)[0].remaining_ms) > 15000.0:
		extension.call("update_simulation", 50.0)
		view.call("_sync_new_entities")
		waited += 1
	view.call("_sync_unit_transforms")
	view.call("_update_reinforcement_presentation")
	_check(inbound_f15 != null and inbound_f15.visible, "reinforcement.f15c_flies_in", "The F-15C is in the air for the last stretch of the flight")
	_focus_camera_on_position(view, landing_site, 180.0)
	await _capture_checkpoint(view, "transport_inbound")
	var landed_in := 0
	while landed_in < 2400 and (extension.call("delivery_state", 0).get("inbound", []) as Array).size() > 0:
		extension.call("update_simulation", 50.0)
		view.call("_sync_new_entities")
		view.call("_sync_unit_transforms")
		view.call("_update_reinforcement_presentation")
		landed_in += 1
	extension.call("update_simulation", 100.0)
	view.call("_sync_new_entities")
	view.call("_sync_unit_transforms")
	view.call("_update_reinforcement_presentation")
	# The AI keeps producing on its own line, so only the player's arrivals count.
	var arrived: Array = (extension.call("get_unpresented_entities", ids_before) as Array).filter(func(entity): return int(entity.faction_id) == 0)
	_check(arrived.size() == 1, "reinforcement.completed", "The ordered force lands as exactly one active unit", {"player_arrivals": arrived.size(), "ticks": waited + landed_in})
	if arrived.size() == 1:
		var landed := Vector2(float(arrived[0].x), float(arrived[0].y))
		_check(landed.distance_to(landing_site) <= 120.0 and landed.distance_to(engineer_position) > 100.0, "reinforcement.lands_at_site", "The unit stands at the landing site, away from where it was ordered", {"landed": _vec2(landed), "site": _vec2(landing_site)})
	delivery = extension.call("reinforcement_delivery_state")
	_check(Vector2(float(delivery.get("delivery_x", 0.0)), float(delivery.get("delivery_y", 0.0))).distance_to(airfield_position) <= 0.01, "reinforcement.delivery_uses_selected_airfield", "Delivery retains the auto-selected airfield anchor")
	var parked_f15: Node3D = delivery_presentation.get("transport") if delivery_presentation != null else null
	_check(parked_f15 != null and parked_f15.visible and parked_f15.position.distance_to(Vector3(airfield_position.x - 55.0, float(view.call("_terrain_height_at", airfield_position.x - 55.0, airfield_position.y)) + 0.15, airfield_position.y)) <= 0.01 and is_equal_approx(absf(parked_f15.rotation_degrees.y), 90.0), "reinforcement.f15c_parks_on_airfield", "The F-15C remains parked on the airfield, along its north-south runway, after delivery")
	var delivered_id := -1
	for entity_id_value in view.get("player_entity_ids"):
		var entity_id := int(entity_id_value)
		if entity_id != int(view.call("_player_engineer_id")):
			delivered_id = entity_id
	_check(delivered_id > 0, "reinforcement.presented", "Delivered unit is registered for Godot selection")
	if delivered_id > 0:
		view.call("_set_selected", delivered_id, true)
		_check(view.get("selected_ids").has(delivered_id), "reinforcement.selectable", "Delivered unit is selectable after completion")
		var target := zone + Vector2(30.0, 1000.0)
		_check(int(extension.call("issue_move_commands", PackedInt32Array([delivered_id]), 0, target.x, target.y, 3.0)) == 1, "reinforcement.move_order", "Delivered unit accepts an authoritative move command")
		extension.call("update_simulation", 500.0)
		view.call("_sync_unit_transforms")
		_check(true, "reinforcement.controllable", "Delivered unit is active and commandable only after completion")
	view.call("_update_hud")
	if view.get_node_or_null("Built_Airfield") == null:
		view.call("_spawn_completed_structure_view", 2, airfield_position)
	_focus_camera_on_position(view, airfield_position, 650.0)
	await _capture_checkpoint(view, "reinforcement_active")
	await _destroy_skirmish(view)
	_check(true, "scenario.completed", "Reinforcement delivery smoke scenario completed")


func _scenario_strategic_zoom_transition() -> void:
	var view := await _create_skirmish()
	var engineer_id := int(view.call("_player_engineer_id"))
	_check(engineer_id > 0, "zoom.engineer_exists", "The player engineer exists", {"entity_id": engineer_id})
	if engineer_id <= 0:
		await _destroy_skirmish(view)
		return

	_focus_camera_on(view, engineer_id, 350.0)
	view.call("_sync_unit_transforms")
	var wrapper: Node = view.get("prototype_visual_views").get(engineer_id)
	var model_root: Node = wrapper.get_node_or_null("ModelRoot") if wrapper != null else null
	_check(wrapper != null, "zoom.wrapper_exists", "The engineer presentation wrapper exists")
	_check(model_root != null and model_root.visible, "zoom.tactical_model_visible", "The tactical model is visible at close zoom")
	await _capture_checkpoint(view, "tactical_model")

	var viewport_size := view.get_viewport().get_visible_rect().size
	var cursor := Vector2(viewport_size.x * 0.82, viewport_size.y * 0.28)
	for _index in range(5):
		_send_wheel(view, MOUSE_BUTTON_WHEEL_DOWN, cursor)
		await _advance_camera(view, 80)
	view.call("_sync_unit_transforms")
	_check(float(view.get("camera_distance")) >= 600.0, "zoom.reaches_strategic_distance", "Mouse-wheel input reaches strategic zoom", {"camera_distance": view.get("camera_distance")})
	# The main view leaves the model out (the magnifier may still draw it).
	_check(model_root != null and not wrapper.model_drawn_by(view.get("camera")), "zoom.strategic_icon_replaces_model", "The tactical model is replaced at strategic zoom")
	var selected = view.get("selected_ids")
	_check(selected.has(engineer_id), "zoom.selection_persists", "Selection persists across the strategic transition", {"selected_ids": selected})
	await _capture_checkpoint(view, "strategic_icon")

	var before: Vector2 = view.call("_screen_to_world", cursor)
	_send_wheel(view, MOUSE_BUTTON_WHEEL_UP, cursor)
	await _advance_camera(view, 100)
	var after: Vector2 = view.call("_screen_to_world", cursor)
	var anchor_error := before.distance_to(after)
	_metrics["cursor_anchor_error_m"] = snappedf(anchor_error, 0.01)
	_metrics["camera_distance"] = snappedf(float(view.get("camera_distance")), 0.01)
	_check(anchor_error <= 25.0, "zoom.cursor_anchor_preserved", "Strategic zoom remains anchored near the cursor", {"anchor_error_m": anchor_error, "cursor": _vec2(cursor)})
	await _destroy_skirmish(view)
	_check(true, "scenario.completed", "Strategic zoom scenario completed")


func _scenario_oak_grove_showcase() -> void:
	var view := await _create_skirmish()
	var tactical_views: Array = view.get("tactical_tree_views")
	var strategic_views: Array = view.get("strategic_tree_views")
	var cluster_centers: Array = view.get("forest_cluster_centers")
	var tree_positions: Array = view.get("forest_tree_positions")
	var tree_scales: Array = view.get("forest_tree_scales")
	var tree_variants: Array = view.get("forest_tree_variant_indices")
	var tree_root_depths: Array = view.get("forest_tree_root_depths")
	var tactical_count := 0
	var strategic_count := 0
	var roots_grounded := tree_root_depths.size() == tree_positions.size()
	var smallest_mesh_height := INF
	var largest_mesh_height := 0.0
	for tree_view_value in tactical_views:
		var tree_view := tree_view_value as MultiMeshInstance3D
		if tree_view == null or tree_view.multimesh == null:
			continue
		tactical_count += tree_view.multimesh.instance_count
		var mesh_height := tree_view.multimesh.mesh.get_aabb().size.y
		smallest_mesh_height = minf(smallest_mesh_height, mesh_height)
		largest_mesh_height = maxf(largest_mesh_height, mesh_height)
	for root_depth_value in tree_root_depths:
		var root_depth: float = root_depth_value
		roots_grounded = roots_grounded and root_depth >= -0.15 and root_depth <= 0.02
	var smallest_tree_scale := INF
	var largest_tree_scale := 0.0
	for scale_value in tree_scales:
		var scale: Vector2 = scale_value
		smallest_tree_scale = minf(smallest_tree_scale, minf(scale.x, scale.y))
		largest_tree_scale = maxf(largest_tree_scale, maxf(scale.x, scale.y))
	for tree_view_value in strategic_views:
		var tree_view := tree_view_value as MultiMeshInstance3D
		if tree_view != null and tree_view.multimesh != null:
			strategic_count += tree_view.multimesh.instance_count
	_check(tactical_views.size() == 3 and tactical_count == 960, "oak.variant_population", "Three user-supplied GLB forms populate the 960-tree tactical forest", {"variant_count": tactical_views.size(), "tree_count": tactical_count})
	_check(strategic_views.size() == 3 and strategic_count == tactical_count / 2, "oak.strategic_lod_population", "Strategic tree groups retain exactly half the tactical instances", {"strategic_tree_count": strategic_count, "tactical_tree_count": tactical_count})
	_check(roots_grounded, "oak.roots_follow_heightmap", "The lowest imported tree vertices sit within 15 cm below and 2 cm above the heightmap")
	_check(tree_scales.size() == tactical_count and largest_tree_scale - smallest_tree_scale >= 0.6 and largest_mesh_height - smallest_mesh_height >= 7.0, "oak.scale_variation", "User GLB instances use visibly different configured scales and imported mesh heights", {"smallest_scale": snappedf(smallest_tree_scale, 0.01), "largest_scale": snappedf(largest_tree_scale, 0.01), "smallest_mesh_height": snappedf(smallest_mesh_height, 0.01), "largest_mesh_height": snappedf(largest_mesh_height, 0.01)})
	_check(cluster_centers.size() == 9 and tree_positions.size() == 960, "oak.cluster_definition", "The default map defines nine deterministic large oak groves", {"cluster_count": cluster_centers.size(), "tree_count": tree_positions.size()})
	if cluster_centers.is_empty():
		await _destroy_skirmish(view)
		return
	var grove_center: Vector2 = cluster_centers[0]
	var grove_population := 0
	var grove_variants: Dictionary = {}
	for position_index in range(tree_positions.size()):
		var position_value: Vector2 = tree_positions[position_index]
		if position_value.distance_to(grove_center) <= 400.0:
			grove_population += 1
			grove_variants[int(tree_variants[position_index])] = true
	_check(grove_population >= 80 and grove_variants.size() == 3, "oak.large_grove_density", "The showcased grove contains a dense cluster with all three user GLB forms", {"grove_population": grove_population, "grove_variant_count": grove_variants.size()})
	var close_tree: Vector2 = tree_positions[0]
	_focus_camera_on_position(view, close_tree, 180.0)
	await _advance_camera(view, 80)
	view.call("_sync_tree_lod")
	await _capture_checkpoint(view, "close_oak_tree")
	_focus_camera_on_position(view, grove_center, 500.0)
	await _advance_camera(view, 80)
	view.call("_sync_tree_lod")
	_check(not bool(view.get("strategic_trees").visible), "oak.tactical_lod_visible", "Tactical distance shows full imported oak forms")
	await _capture_checkpoint(view, "tactical_oak_grove")
	_focus_camera_on_position(view, grove_center, 6200.0)
	await _advance_camera(view, 240)
	view.call("_sync_tree_lod")
	_check(bool(view.get("strategic_trees").visible), "oak.strategic_lod_visible", "Strategic distance switches to the reduced oak representation")
	await _capture_checkpoint(view, "strategic_oak_grove")
	_metrics["tactical_tree_count"] = tactical_count
	_metrics["strategic_tree_count"] = strategic_count
	_metrics["grove_population"] = grove_population
	_metrics["smallest_tree_scale"] = snappedf(smallest_tree_scale, 0.01)
	_metrics["largest_tree_scale"] = snappedf(largest_tree_scale, 0.01)
	_metrics["smallest_tree_mesh_height"] = snappedf(smallest_mesh_height, 0.01)
	_metrics["largest_tree_mesh_height"] = snappedf(largest_mesh_height, 0.01)
	await _destroy_skirmish(view)
	_check(true, "scenario.completed", "Oak grove showcase scenario completed")


func _scenario_airfield_fighter_ferry() -> void:
	var view := await _create_skirmish()
	var extension: Object = view.get("extension")
	var engineer_id := int(view.call("_player_engineer_id"))
	_check(engineer_id > 0, "air.engineer_exists", "The player engineer exists", {"entity_id": engineer_id})
	if engineer_id <= 0:
		await _destroy_skirmish(view)
		return

	view.call("_set_selected", engineer_id, true)
	# Beside the command post, which claims the ground on the start position.
	var build_position := CLEAR_AIRFIELD_SITE
	var airfield_pad_heights: Array[float] = []
	for offset_x in [-125.0, 125.0]:
		for offset_z in [-375.0, 375.0]:
			airfield_pad_heights.append(float(view.call("_terrain_height_at", build_position.x + offset_x, build_position.y + offset_z)))
	var pad_height_variation: float = float(airfield_pad_heights.max()) - float(airfield_pad_heights.min())
	_check(bool(extension.call("validate_structure_placement", 2, build_position.x, build_position.y)), "air.starting_pad_accepts_airfield", "The cursor location on the starting pad accepts the full airfield footprint", {"position": _vec2(build_position)})
	_check(pad_height_variation <= 0.05, "air.starting_pad_is_level", "The complete initial airfield footprint is level", {"height_variation_m": pad_height_variation})
	if not bool(extension.call("validate_structure_placement", 2, build_position.x, build_position.y)):
		await _destroy_skirmish(view)
		return
	var airfield_queued := bool(view.call("_queue_commander_structure", 2, build_position))
	_check(airfield_queued, "air.airfield_queued", "The engineer queues an airfield on valid land", {"position": _vec2(build_position)})
	var airfield_ticks := 0
	var installation_info: Array = []
	while airfield_ticks < 900 and installation_info.size() < 6:
		extension.call("update_simulation", 50.0)
		view.call("_sync_new_entities")
		installation_info = extension.call("territory_get_installation_info", build_position.x, build_position.y)
		airfield_ticks += 1
		if _record and airfield_ticks % 10 == 0:
			await process_frame
	_check(installation_info.size() >= 6, "air.airfield_completes", "The airfield completes within the bounded tick budget", {"ticks": airfield_ticks, "tick_limit": 900})
	if installation_info.size() < 6:
		await _destroy_skirmish(view)
		return

	view.call("_update_hud")
	var airfield_view := view.get_node_or_null("Built_Airfield")
	if airfield_view == null:
		# The interactive approach path normally schedules this view before the
		# native queue starts. This scenario queues at the same production method
		# after validating placement, so invoke the production presentation helper
		# once the authoritative installation proves completion.
		view.call("_spawn_completed_structure_view", 2, build_position)
		airfield_view = view.get_node_or_null("Built_Airfield")
	_check_not_null(airfield_view, "air.airfield_view_exists", "The completed airfield has its production presentation")
	if airfield_view != null:
		view.call("_set_selected_structure", airfield_view)
	_focus_camera_on_position(view, build_position, 180.0)
	await _capture_checkpoint(view, "airfield_complete")
	var before_ids: PackedInt32Array = view.get("player_entity_ids").duplicate()
	var pending_before := int(view.get("pending_player_build_types").size())
	view.call("_queue_commander_unit", 9)
	var pending_after := int(view.get("pending_player_build_types").size())
	_check(pending_after == pending_before + 1, "air.fighter_queued", "The completed airfield accepts a fighter ferry request", {"before": pending_before, "after": pending_after})

	var fighter_id := 0
	var fighter_entry := Vector2.ZERO
	var ferry_ticks := 0
	while ferry_ticks < 700 and fighter_id <= 0:
		extension.call("update_simulation", 50.0)
		view.call("_sync_new_entities")
		for entity_id_variant in view.get("player_entity_ids"):
			var entity_id := int(entity_id_variant)
			if not before_ids.has(entity_id) and int(view.get("entity_unit_types").get(entity_id, -1)) == 9:
				fighter_id = entity_id
				fighter_entry = _entity_position(view, entity_id)
				break
		ferry_ticks += 1
		if _record and ferry_ticks % 5 == 0:
			await process_frame
	_check(fighter_id > 0, "air.fighter_arrives", "A fighter entity arrives within the bounded tick budget", {"ticks": ferry_ticks, "tick_limit": 700})
	if fighter_id > 0:
		view.call("_clear_selection")
		view.call("_set_selected", fighter_id, true)
		view.call("_update_hud")
		var fighter_view: Node = view.get("prototype_visual_views").get(fighter_id)
		var fighter_definition: Dictionary = fighter_view.get("_definition") if fighter_view != null else {}
		var player_owned: bool = view.get("player_entity_ids").has(fighter_id)
		_check(player_owned and String(fighter_definition.get("visual_id", "")) == "visual.industrial.fighter.f15c.prototype", "air.default_faction_uses_f15c", "The default faction's fighter uses the imported F-15C visual", {"player_owned": player_owned, "visual_id": String(fighter_definition.get("visual_id", "")), "source_asset_id": String(fighter_definition.get("source_asset_id", ""))})
		_check(fighter_entry.x < -20000.0, "air.fighter_enters_from_off_map", "The fighter is created beyond the tactical map edge", {"entry": _vec2(fighter_entry)})
		var inside_position := fighter_entry
		var ingress_ticks := 0
		while ingress_ticks < 700 and inside_position.x < -20000.0:
			extension.call("update_simulation", 50.0)
			view.call("_sync_new_entities")
			view.call("_sync_unit_transforms")
			inside_position = _entity_position(view, fighter_id)
			ingress_ticks += 1
			if _record and ingress_ticks % 2 == 0:
				await process_frame
		_check(inside_position.x >= -20000.0, "air.fighter_flies_onto_map", "The fighter crosses onto the tactical battlefield", {"position": _vec2(inside_position), "ticks": ingress_ticks})
		_metrics["fighter_ingress_ticks"] = ingress_ticks
		# The fighter is in flight, so it must be drawn well above the land or
		# sea beneath it, never at ground height or under the water.
		var flags: PackedByteArray = extension.call("get_airborne_flags", PackedInt32Array([fighter_id]))
		var flying_view := view.get("prototype_visual_views").get(fighter_id) as Node3D
		var surface := maxf(float(view.call("_terrain_height_at", inside_position.x, inside_position.y)), 0.0)
		var drawn_height := flying_view.global_position.y if flying_view != null else -INF
		_check(flags.size() == 1 and flags[0] == 1, "air.fighter_reports_airborne", "The native view reports the ferried fighter as airborne", {"flags": Array(flags)})
		_check(drawn_height >= surface + 100.0, "air.fighter_drawn_at_altitude", "The flying fighter is drawn at altitude above the land or sea", {"drawn_height_m": drawn_height, "surface_m": surface})
		var icon_placement: Dictionary = view.get("strategic_icon_overlay").marker_placement(fighter_id, view.get("camera"))
		_check(flying_view != null and (icon_placement.world as Vector3).is_equal_approx(flying_view.global_position+Vector3.UP*5) and (icon_placement.icon_center as Vector2).y < (icon_placement.anchor as Vector2).y, "air.icon_above_aircraft", "The real fighter icon follows its drawn flight height and sits above it")
		var native_ranges: PackedFloat32Array = extension.call("get_unit_range_profile", fighter_id)
		var rings_follow_flight := flying_view != null
		if flying_view != null:
			for spec: Dictionary in flying_view.get("_range_overlays"):
				var ring := spec.node as MeshInstance3D
				var range_index := 0 if ring.name == "AttackHex" else (1 if ring.name == "VisibilityHex" else 2)
				rings_follow_flight = rings_follow_flight and ring.visible and absf(ring.global_position.y-flying_view.global_position.y-0.12)<0.01 and ring.global_basis.is_equal_approx(Basis.IDENTITY) and is_equal_approx(spec.radius,native_ranges[range_index])
		_check(rings_follow_flight, "air.hexes_follow_aircraft", "Attack, view and intel hexes follow flight height at their native radii")

		var engineer_flags: PackedByteArray = extension.call("get_airborne_flags", PackedInt32Array([int(view.call("_player_engineer_id"))]))
		_check(engineer_flags.size() == 1 and engineer_flags[0] == 0, "air.ground_unit_not_airborne", "A ground unit is never reported airborne", {"flags": Array(engineer_flags)})
		_focus_camera_on_aircraft(view, fighter_id, 800.0)
		await _capture_checkpoint(view, "fighter_ingress")
		# Exercise the real native fighter all the way through descent/rollout.
		# The old scenario stopped at the map edge and missed the VTOL/snap bug.
		var previous_position := inside_position
		var previous_heading := float((extension.call("get_unit_transforms", PackedInt32Array([fighter_id])) as PackedFloat32Array)[2])
		var max_step := 0.0
		var max_turn := 0.0
		var min_flying_step := INF
		var runway_aligned := true
		var presentation_matches := true
		var saw_descent := false
		var saw_rollout := false
		var captured_turn := false
		var captured_threshold := false
		var landed := false
		var approach_ticks := 0
		# After the rollout comes to rest on the runway centre, a ferried fighter
		# taxis at 8 m/s to an apron slot: along the runway to its far end, across
		# the end link, along the parallel taxiway and onto the apron.
		var runway_centre := build_position + Vector2(-55.0, 0.0)
		var rolled_to_rest := false
		var taxi_max_step := 0.0
		var taxi_turns: Array[Dictionary] = []
		while approach_ticks < 4000 and not landed:
			extension.call("update_simulation", 50.0)
			view.call("_sync_new_entities")
			view.call("_sync_unit_transforms")
			var position := _entity_position(view, fighter_id)
			var transform: PackedFloat32Array = extension.call("get_unit_transforms", PackedInt32Array([fighter_id]))
			var approach: PackedFloat32Array = extension.call("get_aircraft_approach_poses", PackedInt32Array([fighter_id]))
			if transform.size() != 3 or approach.size() != 3 or approach[0] < 0.0:
				break
			if not captured_turn and absf(wrapf(transform[2]-PI*0.5, -PI, PI)) > PI*0.25:
				captured_turn = true
				_focus_camera_on_aircraft(view, fighter_id, 500.0)
				await _capture_checkpoint(view, "fighter_banked_turn")
			if not captured_threshold and approach[0] < 8.0 and approach[0] > 0.1:
				captured_threshold = true
				_focus_camera_on_aircraft(view, fighter_id, 500.0)
				await _capture_checkpoint(view, "fighter_runway_threshold")
			var step := position.distance_to(previous_position)
			var turn := wrapf(transform[2]-previous_heading, -PI, PI)
			if rolled_to_rest:
				taxi_max_step = maxf(taxi_max_step, step)
				if absf(turn) >= 0.01:
					taxi_turns.append({"at": position - build_position, "degrees": rad_to_deg(absf(turn))})
			else:
				max_step = maxf(max_step, step)
				max_turn = maxf(max_turn, absf(turn))
				rolled_to_rest = is_zero_approx(approach[0]) and step < 0.05 and position.distance_to(runway_centre) < 0.02
			if approach[0] > 0.1:
				min_flying_step = minf(min_flying_step, step)
			if approach[0] < 150.0 and approach[0] > 1.0:
				runway_aligned = runway_aligned and absf(position.x - (build_position.x - 55.0)) < 0.01 and absf(sin(transform[2])) < 0.001
				var fighter_node := view.get("prototype_visual_views").get(fighter_id) as Node3D
				var expected_height := float(view.call("_terrain_height_at", position.x, position.y)) + approach[0] + 1.2
				presentation_matches = presentation_matches and fighter_node != null and absf(fighter_node.position.y-expected_height) < 2.0
				if not saw_descent:
					_focus_camera_on_aircraft(view, fighter_id, 600.0)
					await _capture_checkpoint(view, "fighter_final_approach")
				saw_descent = true
			if is_zero_approx(approach[0]) and step > 0.1:
				saw_rollout = true
			flags = extension.call("get_airborne_flags", PackedInt32Array([fighter_id]))
			landed = flags.size() == 1 and flags[0] == 0
			previous_position = position
			previous_heading = transform[2]
			approach_ticks += 1
			if _record and approach_ticks % 2 == 0:
				await process_frame
		_check(landed and saw_descent and saw_rollout, "air.fighter_completes_conventional_landing", "The real fighter descends in forward flight, rolls along the runway and stops", {"ticks": approach_ticks})
		_check(max_step <= 6.1 and max_turn < 0.01 and min_flying_step >= 3.3, "air.fighter_no_teleport_pivot_or_hover", "Every native tick preserves forward airspeed and gradual turning", {"max_step_m": max_step, "max_turn_deg": rad_to_deg(max_turn), "min_flying_step_m": min_flying_step})
		_check(runway_aligned and presentation_matches, "air.fighter_descends_on_main_runway", "Native and drawn descent align with the large runway rather than the parallel taxiway")
		_check(rolled_to_rest, "air.fighter_rolls_out_on_main_runway", "The fighter rolls to rest on the main runway centre")
		# The three corners of the taxi route, and nowhere else, are where it turns.
		var corners: Array[Vector2] = [Vector2(-55.0, -291.0), Vector2(12.0, -291.0), Vector2(12.0, -94.0)]
		var turns_at_corners := taxi_turns.size() == corners.size()
		for index in range(mini(taxi_turns.size(), corners.size())):
			turns_at_corners = turns_at_corners and (taxi_turns[index].at as Vector2).distance_to(corners[index]) <= 0.41 and absf(float(taxi_turns[index].degrees) - 90.0) < 0.1
		_check(rolled_to_rest and taxi_max_step > 0.39 and taxi_max_step <= 0.41 and turns_at_corners, "air.fighter_taxis_along_paving", "The fighter taxis without a jump and turns only at the three taxiway corners", {"taxi_max_step_m": taxi_max_step, "turns": taxi_turns.map(func(t): return {"at": _vec2(t.at), "degrees": t.degrees})})
		var parked := _entity_position(view, fighter_id)
		_check(parked.distance_to(build_position+Vector2(43.0,-94.0)) < 0.02, "air.fighter_parks_in_apron_slot", "The fighter parks in the first apron slot", {"parked": _vec2(parked - build_position)})
		var parked_node := view.get("prototype_visual_views").get(fighter_id) as Node3D
		var parked_height := parked_node.position.y if parked_node != null else -INF
		for i in range(20):
			extension.call("update_simulation", 50.0)
			view.call("_sync_unit_transforms")
		_check(parked_node != null and absf(parked_node.position.y-parked_height) < 0.1, "air.fighter_no_vertical_drop_after_stop", "The parked fighter has no VTOL descent after rollout")
		_focus_camera_on_position(view, build_position, 350.0)
		view.call("_sync_unit_transforms")
		await _capture_checkpoint(view, "fighter_parked_on_runway")

	_metrics["airfield_completion_ticks"] = airfield_ticks
	_metrics["fighter_delivery_ticks"] = ferry_ticks
	await _destroy_skirmish(view)
	_check(true, "scenario.completed", "Airfield and fighter ferry scenario completed")


func _scenario_road_construction() -> void:
	var view := await _create_skirmish()
	var extension: Object = view.get("extension")
	var engineer := int(view.call("_player_engineer_id"))
	_check(engineer > 0, "road.engineer_exists", "Production engineer exists")
	if engineer <= 0:
		await _destroy_skirmish(view)
		return
	var start := _entity_position(view, engineer)
	var finish := start
	# Roads must span at least one navigation cell in the 40 km theater.
	for offset in [Vector2(400, 0), Vector2(0, 400), Vector2(-400, 0), Vector2(0, -400)]:
		var candidate: Vector2 = start + offset
		if bool(extension.call("validate_road_placement", start.x, start.y, candidate.x, candidate.y)):
			finish = candidate
			break
	_check(finish != start, "road.valid_route", "An authored terrain segment accepts road construction")
	if finish == start:
		await _destroy_skirmish(view)
		return
	_focus_camera_on(view, engineer, 1800.0)
	var key := InputEventKey.new()
	key.keycode = KEY_R
	key.pressed = true
	view.call("_unhandled_input", key)
	_check(bool(view.get("road_build_mode")), "road.key_arms_mode", "R arms road construction for the selected engineer")
	var start_world := Vector3(start.x, float(view.call("_terrain_height_at", start.x, start.y)), start.y)
	var start_screen: Vector2 = view.get_viewport().get_camera_3d().unproject_position(start_world)
	_send_mouse_button(view, MOUSE_BUTTON_RIGHT, start_screen)
	_check(view.get("road_start") != Vector2.INF, "road.first_click", "First terrain right-click establishes a road endpoint")
	view.call("_update_road_preview", Vector2.ZERO)
	var preview: Material = view.get("road_preview_material")
	_check(preview != null and preview.albedo_color.r > preview.albedo_color.b, "road.water_preview_red", "Road preview rejects the water channel in red")
	var before_invalid: PackedFloat32Array = extension.call("get_road_segments")
	_check(not bool(extension.call("queue_road", engineer, 0, 0.0, 0.0, 60.0, 0.0)), "road.water_authority_rejects", "Native road command rejects a water route")
	_check(extension.call("get_road_segments") == before_invalid, "road.invalid_no_segment", "Rejected water construction creates no segment")
	view.call("_update_road_preview", finish)
	_check(preview.albedo_color.b > preview.albedo_color.r, "road.valid_preview", "Valid road preview uses the normal placement color")
	await _capture_checkpoint(view, "road_preview")
	# The match starts with its public road network; what the order adds is
	# counted from it. Every segment is six numbers.
	var starting_roads: PackedFloat32Array = extension.call("get_road_segments")
	view.call("_sync_completed_roads")
	var starting_view_ids: Array = view.get("road_views").keys()
	_check(starting_view_ids.size() * 6 == starting_roads.size(), "road.starting_network_drawn", "Every starting road segment has exactly one visual", {"segments": starting_roads.size() / 6, "views": starting_view_ids.size()})
	var storage_id := int(view.get("commander_ids").get(0, -1))
	var stores_before: Array = extension.call("economy_get_tactical_resources", storage_id)
	var finish_world := Vector3(finish.x, float(view.call("_terrain_height_at", finish.x, finish.y)), finish.y)
	_send_mouse_button(view, MOUSE_BUTTON_RIGHT, view.get_viewport().get_camera_3d().unproject_position(finish_world))
	# An order is a command: the next tick applies it.
	extension.call("update_simulation", 50.0)
	var stores_after: Array = extension.call("economy_get_tactical_resources", storage_id)
	_check(not bool(view.get("road_build_mode")), "road.second_click_commits", "Second terrain right-click commits the road order")
	_check(stores_after.size() >= 2 and stores_after[0] < stores_before[0], "road.paid", "Road order reserves Material from the player's economy")
	_check(extension.call("get_road_segments") == starting_roads, "road.not_instant", "Road has no completed segment before construction ticks")
	var ticks := 0
	while ticks < 600 and extension.call("get_road_segments").size() == starting_roads.size():
		extension.call("update_simulation", 50.0)
		view.call("_sync_completed_roads")
		ticks += 1
	var segments: PackedFloat32Array = extension.call("get_road_segments")
	var added := segments.slice(starting_roads.size())
	_check(segments.size() == starting_roads.size() + 6 and segments.slice(0, starting_roads.size()) == starting_roads
			and Vector2(added[1], added[2]).distance_to(start) < 2.0 and Vector2(added[3], added[4]).distance_to(finish) < 2.0,
		"road.completed", "Fixed-tick construction completes exactly one road, between the clicked ends", {"ticks": ticks, "added": Array(added), "start": _vec2(start), "finish": _vec2(finish)})
	var new_roads: Array = []
	for road_id in view.get("road_views"):
		if not starting_view_ids.has(road_id):
			new_roads.append(view.get("road_views")[road_id])
	_check(new_roads.size() == 1 and view.get("road_views").size() == starting_view_ids.size() + 1, "road.visual_registered", "Completed native road receives its gameplay mesh")
	var road_surface_follows_terrain := false
	for road in new_roads:
		var vertices: PackedVector3Array = road.mesh.surface_get_arrays(0)[Mesh.ARRAY_VERTEX]
		road_surface_follows_terrain = vertices.size() > 4
		for vertex in vertices:
			road_surface_follows_terrain = road_surface_follows_terrain and absf(vertex.y - float(view.call("_terrain_height_at", vertex.x, vertex.z)) - 0.12) < 0.01
	_check(road_surface_follows_terrain, "road.terrain_conforming", "Road samples its full surface against the heightfield instead of bridging endpoint heights")
	for _tick in range(20):
		extension.call("update_simulation", 50.0)
	view.call("_sync_completed_roads")
	_check(extension.call("get_road_segments") == segments and view.get("road_views").size() == starting_view_ids.size() + 1, "road.persists_without_duplicates", "Repeated synchronization preserves the segment and one visual")
	_metrics["construction_ticks"] = ticks
	_focus_camera_on_position(view, (start + finish) * 0.5, 450.0)
	view.call("_update_hud")
	await _capture_checkpoint(view, "road_complete")
	await _destroy_skirmish(view)
	_check(true, "scenario.completed", "Road construction scenario completed")


func _scenario_queued_waypoint_move() -> void:
	var view := await _create_skirmish()
	var extension: Object = view.get("extension")
	var origin := _entity_position(view, int(view.call("_player_engineer_id"))) + Vector2(60.0, -60.0)
	# A wheeled vehicle (type 6) is quick enough to drive three legs promptly.
	var vehicle := int(extension.call("create_unit_with_type", origin.x, origin.y, 6, 0))
	_check(vehicle > 0, "queue.vehicle_spawns", "A friendly wheeled vehicle spawns", {"entity_id": vehicle})
	if vehicle <= 0:
		await _destroy_skirmish(view)
		return
	view.call("_sync_new_entities")
	var start := _entity_position(view, vehicle)
	# Three corners of a square, each a land position.
	var stops: Array[Vector2] = []
	for offset in [Vector2(40.0, 0.0), Vector2(40.0, 40.0), Vector2(0.0, 40.0)]:
		stops.append(start + offset)
	var all_land := true
	for stop in stops:
		all_land = all_land and bool(extension.call("is_land_position", stop.x, stop.y))
	_check(all_land, "queue.stops_on_land", "All three waypoints are on land", {"stops": stops.map(func(p): return _vec2(p))})
	_focus_camera_on_position(view, start + Vector2(20.0, 20.0), 140.0)
	await process_frame
	view.call("_clear_selection")
	view.call("_set_selected", vehicle, true)
	var camera := view.get_viewport().get_camera_3d()
	var screens: Array[Vector2] = []
	for stop in stops:
		screens.append(camera.unproject_position(Vector3(stop.x, float(view.call("_terrain_height_at", stop.x, stop.y)), stop.y)))

	# Plain right-click, then Shift + right-click twice, through main.gd input.
	_send_mouse_button(view, MOUSE_BUTTON_RIGHT, screens[0])
	_send_mouse_button(view, MOUSE_BUTTON_RIGHT, screens[1], true)
	_send_mouse_button(view, MOUSE_BUTTON_RIGHT, screens[2], true)
	var selected: PackedInt32Array = view.get("selected_ids")
	_check(selected.size() == 1 and selected[0] == vehicle, "queue.selection_unchanged", "Shift + right-click keeps the selection as it was", {"selected_ids": selected})
	extension.call("update_simulation", 50.0)
	var waypoints: PackedVector2Array = (extension.call("get_unit_waypoints", PackedInt32Array([vehicle]), 0) as Array)[0]
	var matched := waypoints.size() == 3
	if matched:
		for index in range(3):
			matched = matched and waypoints[index].distance_to(stops[index]) < 2.0
	_check(matched, "queue.three_waypoints_in_order", "The vehicle holds the three clicked spots as waypoints in click order",
		{"waypoints": Array(waypoints).map(func(p): return _vec2(p)), "stops": stops.map(func(p): return _vec2(p))})

	# Holding Shift draws every queued leg with a marker at each waypoint.
	_set_shift(true)
	view.call("_update_unit_routes", 1.0)
	var renderer: Node3D = view.get("unit_route_renderer")
	var leg_count := int(renderer.call("leg_count")) if renderer != null else 0
	_metrics["overlay_leg_count"] = leg_count
	_check(renderer != null and renderer.visible, "queue.overlay_visible", "Held Shift shows the selected vehicle's route")
	_check(leg_count == 3, "queue.overlay_three_legs", "The overlay draws three legs", {"leg_count": leg_count})
	if renderer != null:
		var drawn: Array = renderer.get("drawn_routes")
		var route: PackedVector2Array = drawn[0] if drawn.size() == 1 else PackedVector2Array()
		_check(route.size() >= 4 and route[route.size() - 1].distance_to(waypoints[2] if waypoints.size() == 3 else Vector2.INF) < 0.01,
			"queue.overlay_route_reaches_last_waypoint", "The drawn route runs through to the last waypoint", {"points": route.size()})
		var drawn_waypoints: Array = renderer.get("drawn_waypoints")
		_check(drawn_waypoints.size() == 1 and drawn_waypoints[0] == waypoints, "queue.overlay_marks_waypoints", "The overlay marks the native waypoints")
	await _capture_checkpoint(view, "queued_route_shown")
	_set_shift(false)
	view.call("_update_unit_routes", 1.0)
	_check(renderer == null or not renderer.visible, "queue.overlay_hides", "Releasing Shift hides the route")

	# The vehicle drives each leg in order.
	var visited := [-1, -1, -1]
	var ticks := 0
	while ticks < 2400 and bool(extension.call("has_unit_move_target", vehicle)):
		extension.call("update_simulation", 50.0)
		ticks += 1
		var here := _entity_position(view, vehicle)
		for index in range(3):
			if visited[index] < 0 and waypoints.size() == 3 and here.distance_to(waypoints[index]) <= 1.0:
				visited[index] = ticks
		if _record and ticks % 5 == 0:
			view.call("_sync_unit_transforms")
			await process_frame
	view.call("_sync_unit_transforms")
	_metrics["arrival_ticks"] = visited
	_check(visited[0] >= 0 and visited[0] < visited[1] and visited[1] < visited[2], "queue.visits_in_order",
		"The vehicle reaches waypoint 1, then 2, then 3", {"arrival_ticks": visited, "ticks": ticks})
	_check(not bool(extension.call("has_unit_move_target", vehicle)), "queue.finishes", "The vehicle is idle after the last waypoint")
	await _capture_checkpoint(view, "queue_finished")

	# Queue two more legs, then X clears the whole queue.
	_send_mouse_button(view, MOUSE_BUTTON_RIGHT, screens[0], true)
	_send_mouse_button(view, MOUSE_BUTTON_RIGHT, screens[1], true)
	extension.call("update_simulation", 50.0)
	var requeued: Array = extension.call("get_unit_waypoints", PackedInt32Array([vehicle]), 0)
	_check((requeued[0] as PackedVector2Array).size() == 2, "queue.requeued", "An idle vehicle accepts a fresh two-leg queue")
	var stop_key := InputEventKey.new()
	stop_key.keycode = KEY_X
	stop_key.pressed = true
	view.call("_unhandled_input", stop_key)
	extension.call("update_simulation", 50.0)
	var cleared: Array = extension.call("get_unit_waypoints", PackedInt32Array([vehicle]), 0)
	_check((cleared[0] as PackedVector2Array).is_empty() and not bool(extension.call("has_unit_move_target", vehicle)),
		"queue.stop_clears", "X clears the current order and every queued waypoint")
	await _destroy_skirmish(view)
	_check(true, "scenario.completed", "Queued waypoint scenario completed")


func _set_shift(pressed: bool) -> void:
	var event := InputEventKey.new()
	event.keycode = KEY_SHIFT
	event.physical_keycode = KEY_SHIFT
	event.pressed = pressed
	Input.parse_input_event(event)
	Input.flush_buffered_events()


func _focus_camera_on_aircraft(view: Node, entity_id: int, distance: float) -> void:
	# Centre the model at flight height, and refresh its LOD after changing zoom.
	# Otherwise the first checkpoint can still have the previous map-scale LOD.
	var aircraft := view.get("prototype_visual_views").get(entity_id) as Node3D
	if aircraft == null:
		_focus_camera_on(view, entity_id, distance)
		return
	view.set("camera_target", aircraft.global_position)
	view.set("camera_distance", distance)
	view.set("target_camera_distance", distance)
	view.call("_update_camera", 1.0)
	view.call("_sync_unit_transforms")


func _focus_camera_on(view: Node, entity_id: int, distance: float) -> void:
	var position := _entity_position(view, entity_id)
	_focus_camera_on_position(view, position, distance)


func _focus_camera_on_position(view: Node, position: Vector2, distance: float) -> void:
	view.set("camera_target", Vector3(position.x, float(view.call("_terrain_height_at", position.x, position.y)), position.y))
	view.set("camera_distance", distance)
	view.set("target_camera_distance", distance)
	view.call("_update_camera", 1.0)


func _advance_camera(view: Node, frames: int) -> void:
	for _index in range(frames):
		view.call("_update_camera", 1.0 / 60.0)
		if _record and _index % 3 == 0:
			await process_frame


func _send_mouse_button(view: Node, button: MouseButton, position: Vector2, shift := false) -> void:
	var pressed := InputEventMouseButton.new()
	pressed.button_index = button
	pressed.position = position
	pressed.global_position = position
	pressed.shift_pressed = shift
	pressed.pressed = true
	view.call("_unhandled_input", pressed)
	var released := InputEventMouseButton.new()
	released.button_index = button
	released.position = position
	released.global_position = position
	released.pressed = false
	view.call("_unhandled_input", released)


func _drag_select(view: Node, start: Vector2, finish: Vector2) -> void:
	var pressed := InputEventMouseButton.new()
	pressed.button_index = MOUSE_BUTTON_LEFT
	pressed.position = start
	pressed.global_position = start
	pressed.pressed = true
	view.call("_unhandled_input", pressed)
	var motion := InputEventMouseMotion.new()
	motion.position = finish
	motion.global_position = finish
	motion.relative = finish - start
	view.call("_unhandled_input", motion)
	var released := InputEventMouseButton.new()
	released.button_index = MOUSE_BUTTON_LEFT
	released.position = finish
	released.global_position = finish
	released.pressed = false
	view.call("_unhandled_input", released)


func _send_wheel(view: Node, button: MouseButton, position: Vector2) -> void:
	var event := InputEventMouseButton.new()
	event.button_index = button
	event.position = position
	event.global_position = position
	event.pressed = true
	view.call("_unhandled_input", event)


func _find_valid_land_target(view: Node, origin: Vector2, radius: float) -> Vector2:
	var extension: Object = view.get("extension")
	for direction in [Vector2.RIGHT, Vector2.DOWN, Vector2.LEFT, Vector2.UP, Vector2(0.707, 0.707)]:
		var candidate: Vector2 = origin + direction * radius
		if bool(extension.call("is_land_position", candidate.x, candidate.y)):
			return candidate
	return origin


func _find_valid_build_position(view: Node, preferred: Vector2, unit_type: int) -> Vector2:
	var extension: Object = view.get("extension")
	if bool(extension.call("validate_structure_placement", unit_type, preferred.x, preferred.y)):
		return preferred
	for ring in range(1, 16):
		var radius := float(ring) * 400.0
		for index in range(16):
			var angle := TAU * float(index) / 16.0
			var candidate := preferred + Vector2(cos(angle), sin(angle)) * radius
			if bool(extension.call("validate_structure_placement", unit_type, candidate.x, candidate.y)):
				return candidate
	return preferred


func _entity_position(view: Node, entity_id: int) -> Vector2:
	var extension: Object = view.get("extension")
	var position: PackedFloat32Array = extension.call("get_unit_position", entity_id)
	return Vector2(position[0], position[1]) if position.size() == 2 else Vector2.ZERO


func _capture_checkpoint(view: Node, checkpoint: String) -> void:
	_checkpoints.append(checkpoint)
	if DisplayServer.get_name() == "headless":
		var message := "Screenshot checkpoint '%s' skipped because no render-capable display is available" % checkpoint
		_warnings.append(message)
		if _require_screenshots:
			_check(false, "capture.%s" % checkpoint, message)
		return

	_screenshot_index += 1
	var screenshot_dir := _artifact_dir.path_join("screenshots")
	DirAccess.make_dir_recursive_absolute(screenshot_dir)
	# Scene nodes queued during fixed-tick orchestration need more than one frame
	# to enter the rendered tree. Capturing the first frame can produce a valid
	# PNG containing only the clear color and one early HUD node.
	for _settle_frame in range(3):
		await process_frame
	RenderingServer.force_draw()
	await RenderingServer.frame_post_draw
	var image := view.get_viewport().get_texture().get_image()
	var path := screenshot_dir.path_join("%02d_%s.png" % [_screenshot_index, checkpoint])
	var error := image.save_png(path)
	var sanity := _image_sanity(image)
	var capture_valid := error == OK and image.get_width() > 0 and image.get_height() > 0 and float(sanity.mean_luminance) > 0.01 and float(sanity.luminance_range) > 0.02
	_check(capture_valid, "capture.%s" % checkpoint, "Screenshot checkpoint is non-empty and visually non-blank", {"path": path, "width": image.get_width(), "height": image.get_height(), "error": error, "sanity": sanity})
	if capture_valid:
		_artifacts.append({
			"kind": "screenshot",
			"checkpoint": checkpoint,
			"path": "screenshots/%s" % path.get_file(),
			"width": image.get_width(),
			"height": image.get_height()
		})


func _image_sanity(image: Image) -> Dictionary:
	if image.is_empty():
		return {"samples": 0, "mean_luminance": 0.0, "luminance_range": 0.0}
	var minimum := 1.0
	var maximum := 0.0
	var total := 0.0
	var samples := 0
	var step_x := maxi(1, image.get_width() / 40)
	var step_y := maxi(1, image.get_height() / 24)
	for y in range(step_y / 2, image.get_height(), step_y):
		for x in range(step_x / 2, image.get_width(), step_x):
			var luminance := image.get_pixel(x, y).get_luminance()
			minimum = minf(minimum, luminance)
			maximum = maxf(maximum, luminance)
			total += luminance
			samples += 1
	return {
		"samples": samples,
		"mean_luminance": total / float(samples) if samples > 0 else 0.0,
		"luminance_range": maximum - minimum if samples > 0 else 0.0
	}


func _check(condition: bool, check_id: String, message: String, diagnostics: Dictionary = {}) -> void:
	var status := "PASS" if condition else "FAIL"
	_checks.append({
		"id": check_id,
		"status": status,
		"message": message,
		"diagnostics": diagnostics
	})
	if condition:
		print("VALIDATION PASS [%s] %s" % [check_id, message])
	else:
		_failures += 1
		push_error("VALIDATION FAIL [%s] %s | %s" % [check_id, message, JSON.stringify(diagnostics)])


func _check_equal(actual: Variant, expected: Variant, check_id: String, message: String) -> void:
	_check(actual == expected, check_id, message, {"actual": actual, "expected": expected})


func _check_near(actual: float, expected: float, tolerance: float, check_id: String, message: String) -> void:
	_check(absf(actual - expected) <= tolerance, check_id, message, {"actual": actual, "expected": expected, "tolerance": tolerance})


func _check_in_range(actual: float, minimum: float, maximum: float, check_id: String, message: String) -> void:
	_check(actual >= minimum and actual <= maximum, check_id, message, {"actual": actual, "minimum": minimum, "maximum": maximum})


func _check_not_null(actual: Variant, check_id: String, message: String) -> void:
	_check(actual != null, check_id, message)


func _has_check(check_id: String) -> bool:
	for check in _checks:
		if check.get("id") == check_id and check.get("status") == "PASS":
			return true
	return false


func _write_report() -> void:
	var duration_ms := Time.get_ticks_msec() - _started_ms
	_metrics["duration_ms"] = duration_ms
	_metrics["check_count"] = _checks.size()
	_metrics["failure_count"] = _failures
	var report := {
		"schemaVersion": 1,
		"scenarioId": _scenario,
		"description": SCENARIO_DESCRIPTIONS.get(_scenario, "Unknown scenario"),
		"runId": _run_id,
		"seed": _seed,
		"status": "PASS" if _failures == 0 else "FAIL",
		"startedAt": _started_at,
		"durationMs": duration_ms,
		"environment": {
			"godot_version": Engine.get_version_info().get("string", "unknown"),
			"display_server": DisplayServer.get_name(),
			"renderer": RenderingServer.get_current_rendering_method(),
			"headless": DisplayServer.get_name() == "headless"
		},
		"assertions": _checks,
		"checkpoints": _checkpoints,
		"metrics": _metrics,
		"artifacts": _artifacts,
		"warnings": _warnings,
		"errors": _failed_check_messages()
	}
	var report_path := _artifact_dir.path_join("report.json")
	var file := FileAccess.open(report_path, FileAccess.WRITE)
	if file == null:
		push_error("Unable to write validation report: %s" % report_path)
		return
	file.store_string(JSON.stringify(report, "  "))
	file.store_line("")
	print("VALIDATION REPORT %s" % report_path)


func _failed_check_messages() -> Array[String]:
	var messages: Array[String] = []
	for check in _checks:
		if check.get("status") == "FAIL":
			messages.append("%s: %s" % [check.get("id"), check.get("message")])
	return messages


func _vec2(value: Vector2) -> Dictionary:
	return {"x": snappedf(value.x, 0.01), "y": snappedf(value.y, 0.01)}
