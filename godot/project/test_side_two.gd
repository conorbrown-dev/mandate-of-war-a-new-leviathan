extends SceneTree
## The real playable view playing the second side, as the player who joins a network
## match does: its own units, camera, command post, stores and orders, the first side
## hidden by fog until seen, and the result told from this side. No network here; the
## computer opponent is off, since offline it would command the second side.

var checks := 0
var failures := 0
const OUTPOST := 100


func check(condition: bool, reason: String) -> void:
	checks += 1
	if not condition:
		push_error(reason)
		failures += 1


func _initialize() -> void:
	_run.call_deferred()


func _mouse(view: Node, button: MouseButton, at: Vector2) -> void:
	for pressed in [true, false]:
		var event := InputEventMouseButton.new()
		event.button_index = button
		event.pressed = pressed
		event.position = at
		event.global_position = at
		view._unhandled_input(event)


func _ticks(view: Node, count: int) -> void:
	for _tick in range(count):
		view.extension.call("update_simulation", 50.0)


func _position(view: Node, id: int) -> Vector2:
	var at: PackedFloat32Array = view.extension.call("get_unit_position", id)
	return Vector2(at[0], at[1])


func _screen_of(view: Node, ground: Vector2) -> Vector2:
	return view.camera.unproject_position(Vector3(ground.x, view._terrain_height_at(ground.x, ground.y), ground.y))


func _materials(view: Node, side: int) -> float:
	return float(view.extension.call("economy_get_tactical_resources", int(view.commander_ids.get(side, -1)))[0])


func _valid_site(view: Node) -> Vector2:
	var engineer := _position(view, int(view.engineer_ids.get(1, -1)))
	var size: Vector2 = view.get_viewport().get_visible_rect().size
	for row in range(10):
		for column in range(2, 15):
			var screen := Vector2(size.x * column / 16.0, size.y * (0.3 + row * 0.05))
			if view._blueprint_at_screen(screen) >= 0:
				continue
			var ground: Vector2 = view._screen_to_world(screen)
			var site: Dictionary = view.extension.call("get_structure_site", OUTPOST - 100, ground.x, ground.y)
			if ground.distance_to(engineer) > 200.0 and bool(site.get("buildable", false)) and not bool(site.get("earthworks", true)):
				return screen
	return Vector2.INF


func _test_start(view: Node) -> void:
	var own := int(view.engineer_ids.get(1, -1))
	var theirs := int(view.engineer_ids.get(0, -1))
	check(own > 0 and theirs > 0, "both sides have an engineer")
	check(view._player_engineer_id() == own, "this player's engineer is the second side's")
	check(view.selected_ids.has(own) and not view.selected_ids.has(theirs), "the match starts with this side's engineer selected")
	check(view.player_entity_ids.has(own) and view.ai_entity_ids.has(theirs), "own units are friendly and the first side's are hostile")
	check(view.entity_base_colors.get(own) == view.PLAYER_FACTION_COLOR and view.entity_base_colors.get(theirs) == view.AI_FACTION_COLOR, "colours are from this side's view")
	var spawn: Array = view.scenario_definition.ai.spawn
	check(Vector2(view.camera_target.x, view.camera_target.z).distance_to(Vector2(float(spawn[0]), float(spawn[1]))) < 5.0, "the camera starts over this side's base")
	check((view.command_post_views.get(1) as Node3D).visible, "this side's command post is drawn")
	check(not (view.command_post_views.get(0) as Node3D).visible, "the first side's command post starts hidden")
	view._sync_vision()
	check(not view._is_unit_shown(theirs) and view._is_unit_shown(own), "fog hides the first side's engineer and never this side's")
	check(view.combat_effects.viewer == 1 and view.radio_announcer.listener_faction == 1, "sounds and radio reports are this side's")


func _test_hud(view: Node) -> void:
	view.extension.call("reinforcement_delivery_set_resources", 1, 777.0, 333.0)
	view._update_hud()
	var shown: Array = view.command_hud.snapshot.get("tactical_resources", [])
	check(shown.size() > 0 and absf(float(shown[0]) - 777.0) < 1.0, "the HUD shows this side's stores: %s" % [shown])
	check(not view.reinforcement_delivery_enabled, "the first side's reinforcement delivery is not offered here")


func _test_command_post(view: Node) -> void:
	var snapshot: Dictionary = view._command_post_snapshot(1)
	check(String(snapshot.get("name", "")) == "FORWARD COMMAND POST", "this side's post is named as one's own: %s" % snapshot.get("name", ""))
	check(String(view._command_post_snapshot(0, false).get("name", "")) == "ENEMY COMMAND POST", "the first side's post is named as the enemy's")


func _test_orders(view: Node) -> void:
	var own := int(view.engineer_ids.get(1, -1))
	view._clear_selection()
	view._set_selected(own, true)
	var start := _position(view, own)
	var goal := start + Vector2(-40.0, 0.0)
	_mouse(view, MOUSE_BUTTON_RIGHT, _screen_of(view, goal))
	_ticks(view, 200)
	check(_position(view, own).distance_to(goal) < start.distance_to(goal) - 5.0, "a right-click moves this side's engineer")
	view._issue_stop_order()
	_ticks(view, 2)

	var recon_type := -1
	for entry in view.extension.call("get_build_catalog", 1):
		if bool(entry.get("flight_plan", false)):
			recon_type = int(entry.type)
			break
	check(recon_type >= 0, "this side has a recon plane to order")
	var funds := _materials(view, 1)
	var other_funds := _materials(view, 0)
	view._begin_recon_targeting(recon_type)
	_mouse(view, MOUSE_BUTTON_RIGHT, _screen_of(view, start + Vector2(-200.0, 100.0)))
	check(view.fuel_supply_status.contains("RECON FLIGHT INBOUND"), "this side orders a recon flight: '%s'" % view.fuel_supply_status)
	check(_materials(view, 1) < funds and _materials(view, 0) >= other_funds, "and pays for it from its own stores")

	view._clear_selection()
	view._set_selected(own, true)
	var site := _valid_site(view)
	check(site != Vector2.INF, "a buildable site is on screen")
	if site != Vector2.INF:
		view._begin_build_placement(OUTPOST)
		_mouse(view, MOUSE_BUTTON_RIGHT, site)
		check(not view.pending_build_order.is_empty(), "this side's engineer takes a build order")
		_ticks(view, 5)
		check((view.extension.call("get_pending_builds", own) as Array).size() + (view.extension.call("get_pending_builds", int(view.commander_ids.get(1, -1))) as Array).size() > 0 or view.placed_builds_seen > 0, "and the simulation holds it")


func _test_discovery(view: Node) -> void:
	var post: Node3D = view.command_post_views.get(0)
	var spot := Vector2(post.global_position.x, post.global_position.z)
	var scout: int = view.extension.call("create_unit_with_type", spot.x + 60.0, spot.y + 60.0, 0, 1)
	check(scout > 0, "a scout is placed beside the first side's post")
	_ticks(view, 10)
	view._sync_vision()
	check(view.enemy_post_discovered and post.visible, "scouting shows the first side's command post")
	check(view._is_unit_shown(scout), "the scout is shown to its own side")


func _test_result(view: Node) -> void:
	# The simulation reports results by side number; the view tells them from its own side.
	var raw := {"result": 0, "key_sites_player": 2, "key_sites_enemy": 5, "key_site_hold_player_seconds": 1.0, "key_site_hold_enemy_seconds": 9.0}
	var mine: Dictionary = view._local_match_state(raw)
	check(int(mine.result) == 1, "a first-side win is this side's defeat")
	check(int(mine.key_sites_player) == 5 and int(mine.key_sites_enemy) == 2, "held key sites are counted from this side")
	check(is_equal_approx(float(mine.key_site_hold_player_seconds), 9.0) and is_equal_approx(float(mine.key_site_hold_enemy_seconds), 1.0), "and so are the hold times")
	check(int(view._local_match_state({"result": 1}).result) == 0, "a second-side win is this side's victory")
	check(int(view._local_match_state({"result": 2}).result) == 2 and int(view._local_match_state({"result": -1}).result) == -1, "a draw and an unfinished match stay as they are")


func _run() -> void:
	var view: Node = load("res://main.tscn").instantiate()
	root.add_child(view)
	await process_frame
	await process_frame
	view.assault_enabled = false
	view.set("local_side", 1)
	view._on_start_skirmish_pressed()
	view.extension.call("skirmish_set_ai_enabled", false)
	view.target_camera_distance = 900.0
	view.camera_distance = 900.0
	for _frame in range(4):
		await process_frame
	_test_start(view)
	_test_command_post(view)
	_test_hud(view)
	_test_orders(view)
	_test_discovery(view)
	if view.has_method("_local_match_state"):
		_test_result(view)
	else:
		check(false, "the view tells the match result from its own side")
	view.queue_free()
	await process_frame
	var mixer_deadline := Time.get_ticks_msec() + 150
	while Time.get_ticks_msec() < mixer_deadline:
		await process_frame
	print("SIDE_TWO checks=%d failures=%d" % [checks, failures])
	quit(1 if failures else 0)
