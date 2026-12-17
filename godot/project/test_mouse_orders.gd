extends SceneTree
## Which mouse button does what while an order waits for its map location,
## through the real game and its input handler.
## - Left-click gives the location: builds, roads, forward operating bases,
##   recon flights, paradrops, the delivery airfield, claim and demolish.
##   The same click is not also a move order.
## - Right-click cancels, gives no order and leaves the selection alone.

var checks := 0
var failures := 0
const OUTPOST := 100
const SCOUT_CAR := 13


func check(condition: bool, reason: String) -> void:
	checks += 1
	if not condition:
		push_error(reason)
		failures += 1


func _initialize() -> void:
	_run.call_deferred()


func _mouse(view: Node, button: MouseButton, at: Vector2, shift := false) -> void:
	for pressed in [true, false]:
		var event := InputEventMouseButton.new()
		event.button_index = button
		event.pressed = pressed
		event.shift_pressed = shift
		event.position = at
		event.global_position = at
		view._unhandled_input(event)


func _cancel(view: Node, at: Vector2) -> void:
	_mouse(view, MOUSE_BUTTON_RIGHT, at)


func _place(view: Node, at: Vector2, shift := false) -> void:
	_mouse(view, MOUSE_BUTTON_LEFT, at, shift)


func _key(view: Node, keycode: Key) -> void:
	var event := InputEventKey.new()
	event.keycode = keycode
	event.pressed = true
	view._unhandled_input(event)


func _ticks(view: Node, count: int) -> void:
	for _tick in range(count):
		view.extension.call("update_simulation", 50.0)


func _materials(view: Node) -> float:
	return float(view.extension.call("economy_get_tactical_resources", int(view.commander_ids.get(0, -1)))[0])


func _queue_size(view: Node) -> int:
	return (view.extension.call("get_hud_state", 0, int(view.commander_ids.get(0, -1)), -1, 0.0, 0.0, false).get("production_queue", []) as Array).size()


func _position(view: Node, id: int) -> Vector2:
	var at: PackedFloat32Array = view.extension.call("get_unit_position", id)
	return Vector2(at[0], at[1])


# Only the engineer is selected, so a stray move order would drive it away.
func _select_engineer(view: Node) -> void:
	view._clear_selection()
	view._set_selected(view._player_engineer_id(), true)


func _stayed(view: Node, from: Vector2, what: String) -> void:
	_ticks(view, 100)
	check(_position(view, view._player_engineer_id()).distance_to(from) < 0.5, "%s: the placing click neither moves nor reselects" % what)


func _test_recon(view: Node, aim: Vector2) -> void:
	_select_engineer(view)
	var start := _position(view, view._player_engineer_id())
	view._begin_recon_targeting()
	check(view.fuel_supply_status.contains("LEFT-CLICK") and view.fuel_supply_status.contains("RIGHT-CLICK CANCELS"), "recon: the prompt names both buttons: '%s'" % view.fuel_supply_status)
	var queued := _queue_size(view)
	var funds := _materials(view)
	_cancel(view, aim)
	_ticks(view, 1)
	check(not view.recon_targeting, "recon: a right-click cancels")
	check(_queue_size(view) == queued and _materials(view) >= funds, "recon: the cancelling click orders no plane")
	check(not view.selecting and view.selected_ids.has(view._player_engineer_id()), "recon: the cancelling click keeps the selection")
	view._begin_recon_targeting()
	_place(view, aim)
	check(not view.recon_targeting and view.fuel_supply_status.contains("RECON FLIGHT INBOUND"), "recon: a left-click sends the flight there: '%s'" % view.fuel_supply_status)
	_stayed(view, start, "recon")


func _test_paradrop(view: Node, aim: Vector2) -> void:
	_select_engineer(view)
	var start := _position(view, view._player_engineer_id())
	view._begin_paradrop_targeting(SCOUT_CAR)
	check(view.fuel_supply_status.contains("LEFT-CLICK") and view.fuel_supply_status.contains("RIGHT-CLICK CANCELS"), "paradrop: the prompt names both buttons: '%s'" % view.fuel_supply_status)
	var funds := _materials(view)
	_cancel(view, aim)
	_ticks(view, 1)
	check(view.paradrop_targeting_type == -1 and _materials(view) >= funds, "paradrop: a right-click cancels and orders nothing")
	check(not view.fuel_supply_status.contains("PARADROP INBOUND") and not view.fuel_supply_status.contains("PARADROP REFUSED"), "paradrop: no drop was attempted")
	view._begin_paradrop_targeting(SCOUT_CAR)
	_place(view, aim)
	check(view.paradrop_targeting_type == -1 and (view.fuel_supply_status.contains("PARADROP INBOUND") or view.fuel_supply_status.contains("PARADROP REFUSED")), "paradrop: a left-click orders the drop there: '%s'" % view.fuel_supply_status)
	_stayed(view, start, "paradrop")


func _test_delivery_airfield(view: Node, aim: Vector2) -> void:
	_select_engineer(view)
	var start := _position(view, view._player_engineer_id())
	view.reinforcement_delivery_selecting = true
	view.reinforcement_delivery_status = "SELECT"
	_cancel(view, aim)
	check(not view.reinforcement_delivery_selecting and view.reinforcement_delivery_status != "SELECT" and not view.selecting, "delivery airfield: a right-click cancels and drops the prompt")
	view.reinforcement_delivery_selecting = true
	view.reinforcement_delivery_status = "SELECT"
	_place(view, aim)
	check(not view.reinforcement_delivery_selecting and view.reinforcement_delivery_status != "SELECT" and not view.reinforcement_delivery_status.is_empty(), "delivery airfield: a left-click makes the choice: '%s'" % view.reinforcement_delivery_status)
	_stayed(view, start, "delivery airfield")
	view.reinforcement_delivery_selecting = true
	_key(view, KEY_ESCAPE)
	check(not view.reinforcement_delivery_selecting, "delivery airfield: Escape cancels")


func _test_fob(view: Node, aim: Vector2) -> void:
	_select_engineer(view)
	var start := _position(view, view._player_engineer_id())
	view.fob_build_mode = true
	_cancel(view, aim)
	check(not view.fob_build_mode and not view.selecting and view.selected_ids.has(view._player_engineer_id()), "FOB: a right-click cancels and keeps the selection")
	view.fob_build_mode = true
	_place(view, aim)
	check(not view.fob_build_mode, "FOB: a left-click places and ends the mode")
	_stayed(view, start, "FOB")


func _test_claim_and_demolish(view: Node, aim: Vector2) -> void:
	for mode in [1, 2]:
		_select_engineer(view)
		view._set_material_order_mode(mode)
		_cancel(view, aim)
		check(view.material_order_mode == 0 and not view.selecting and view.selected_ids.has(view._player_engineer_id()), "claim/demolish %d: a right-click cancels and keeps the selection" % mode)


func _test_switching(view: Node) -> void:
	_select_engineer(view)
	view._begin_recon_targeting()
	view._begin_build_placement(OUTPOST)
	check(view.build_mode_type == OUTPOST and not view.recon_targeting, "choosing a build drops a waiting recon target")
	view._set_material_order_mode(1)
	check(view.material_order_mode == 1 and view.build_mode_type == -1, "choosing claim drops a waiting build")
	view._cancel_tactical_modes()


# Screen points whose ground the native rules accept for an outpost, nearest the
# engineer first and far enough apart that their footprints do not overlap.
func _valid_sites(view: Node, wanted: int) -> Array[Vector2]:
	var engineer := _position(view, view._player_engineer_id())
	var candidates: Array = []
	var size: Vector2 = view.get_viewport().get_visible_rect().size
	for row in range(12):
		for column in range(1, 16):
			var screen := Vector2(size.x * column / 16.0, size.y * (0.2 + row * 0.05))
			if view._blueprint_at_screen(screen) >= 0:
				continue
			var ground: Vector2 = view._screen_to_world(screen)
			var site: Dictionary = view.extension.call("get_structure_site", OUTPOST - 100, ground.x, ground.y)
			if bool(site.get("buildable", false)) and not bool(site.get("earthworks", true)):
				candidates.append([ground.distance_to(engineer), screen, ground])
	candidates.sort_custom(func(a, b): return a[0] < b[0])
	var screens: Array[Vector2] = []
	var grounds: Array[Vector2] = []
	for candidate in candidates:
		var clear: bool = candidate[0] > 350.0
		for other in grounds:
			clear = clear and other.distance_to(candidate[2]) > 270.0
		if clear:
			screens.append(candidate[1])
			grounds.append(candidate[2])
			if screens.size() == wanted:
				break
	return screens


func _test_build(view: Node) -> void:
	_select_engineer(view)
	var sites := _valid_sites(view, 2)
	check(sites.size() == 2, "build: two buildable sites are on screen")
	if sites.size() < 2:
		return
	view._begin_build_placement(OUTPOST)
	_cancel(view, sites[0])
	check(view.build_mode_type == -1 and view.pending_build_order.is_empty(), "build: a right-click cancels and orders nothing")
	check(not view.selecting and view.selected_ids.has(view._player_engineer_id()), "build: the cancelling click keeps the selection")
	view._begin_build_placement(OUTPOST)
	# A structure stands where the build grid puts it, not at the exact click.
	var first: Vector2 = view._resolve_build_target(OUTPOST, view._screen_to_world(sites[0]))
	_place(view, sites[0])
	check(view.build_mode_type == -1 and not view.pending_build_order.is_empty() and (view.pending_build_order.get("target", Vector2.INF) as Vector2).distance_to(first) < 1.0, "build: a left-click orders the build there")
	view._begin_build_placement(OUTPOST)
	_place(view, sites[0])
	check(view.build_mode_type == OUTPOST and view.queued_build_orders.is_empty(), "build: a left-click on a taken site is refused and placement stays")
	_place(view, sites[1], true)
	check(view.build_mode_type == OUTPOST and view.queued_build_orders.size() == 1, "build: Shift+left-click queues and keeps placing")
	_cancel(view, sites[1])
	check(view.build_mode_type == -1 and view.queued_build_orders.size() == 1 and not view.pending_build_order.is_empty(), "build: right-click ends placement and keeps the orders given")
	view._issue_stop_order()
	_ticks(view, 2)


func _test_road(view: Node) -> void:
	_select_engineer(view)
	var size: Vector2 = view.get_viewport().get_visible_rect().size
	var ends: Array[Vector2] = []
	for first in [Vector2(0.30, 0.55), Vector2(0.55, 0.65), Vector2(0.65, 0.45)]:
		for second in [Vector2(0.45, 0.55), Vector2(0.70, 0.65), Vector2(0.50, 0.40)]:
			var a: Vector2 = view._screen_to_world(size * first)
			var b: Vector2 = view._screen_to_world(size * second)
			if ends.is_empty() and a.distance_to(b) > 100.0 and bool(view.extension.call("validate_road_placement", a.x, a.y, b.x, b.y)):
				ends = [size * first, size * second]
	check(ends.size() == 2, "road: a buildable route is on screen")
	if ends.size() < 2:
		return
	var funds := _materials(view)
	view._begin_road_placement()
	_place(view, ends[0])
	check(view.road_build_mode and view.road_start != Vector2.INF, "road: the first left-click sets the start")
	_cancel(view, ends[1])
	_ticks(view, 1)
	check(not view.road_build_mode and view.road_start == Vector2.INF and _materials(view) >= funds, "road: a right-click cancels and orders nothing")
	view._begin_road_placement()
	_key(view, KEY_ESCAPE)
	check(not view.road_build_mode, "road: Escape cancels")
	funds = _materials(view)
	view._begin_road_placement()
	_place(view, ends[0])
	_place(view, ends[1])
	_ticks(view, 1)
	check(not view.road_build_mode and _materials(view) < funds, "road: the second left-click orders the road")


func _drag(view: Node, from: Vector2, to: Vector2) -> void:
	for step in [[from, true], [to, false]]:
		var event := InputEventMouseButton.new()
		event.button_index = MOUSE_BUTTON_LEFT
		event.pressed = step[1]
		event.position = step[0]
		event.global_position = step[0]
		view._unhandled_input(event)


# As SupCom does it: dragging while placing lays a row.
func _test_build_row(view: Node) -> void:
	_select_engineer(view)
	view._issue_stop_order()
	_ticks(view, 2)
	view._sync_build_orders()
	var sites := _valid_sites(view, 2)
	if sites.size() < 2:
		check(false, "row: two buildable sites are on screen")
		return
	view._begin_build_placement(OUTPOST)
	var row: Array[Vector2] = view._build_row(sites[0], sites[1])
	check(row.size() >= 2, "row: a drag covers several sites (%d)" % row.size())
	for i in row.size():
		for j in i:
			check(absf(row[i].x - row[j].x) > 1.0 or absf(row[i].y - row[j].y) > 1.0, "row: no two on one spot")
	_drag(view, sites[0], sites[1])
	check(view.build_mode_type == -1 and not view.selecting and view.queued_build_orders.size() == row.size() - 1 and not view.pending_build_order.is_empty(), "row: a drag orders the row and ends placement")
	_ticks(view, 2)
	var held := (view.extension.call("get_pending_builds", view._player_engineer_id()) as Array).size()
	check(held == row.size(), "row: the simulation holds every one (%d of %d)" % [held, row.size()])
	view._issue_stop_order()
	_ticks(view, 2)


# A right-click on a seen enemy attacks it; on open ground it moves.
func _test_right_click_attack(view: Node) -> void:
	view._clear_selection()
	var home := _position(view, view._player_engineer_id())
	var attacker: int = view.extension.call("create_unit_with_type", home.x + 300.0, home.y + 300.0, 0, 0)
	var enemy: int = view.extension.call("create_unit_with_type", home.x + 450.0, home.y + 300.0, 3, 1)
	check(attacker >= 0 and enemy >= 0, "attack: test units were created")
	view.camera_target = Vector3(home.x + 375.0, view.camera_target.y, home.y + 300.0)
	for _frame in range(30):
		_ticks(view, 1)
		await process_frame
	view._set_selected(attacker, true)
	var at: Vector2 = view.camera.unproject_position(view._entity_pick_position(enemy))
	check(view._enemy_under_cursor(at) == enemy, "attack: the seen enemy is found under the cursor")
	check(view._enemy_under_cursor(at + Vector2(0.0, 250.0)) == -1, "attack: open ground holds no enemy")
	_mouse(view, MOUSE_BUTTON_RIGHT, at)
	check(view.last_context_attack == enemy, "attack: a right-click on the enemy attacks it")
	_mouse(view, MOUSE_BUTTON_RIGHT, at + Vector2(0.0, 250.0))
	check(view.last_context_attack == -1, "attack: a right-click on open ground is a move")
	_mouse(view, MOUSE_BUTTON_RIGHT, at, true)
	check(view.last_context_attack == -1, "attack: Shift+right-click on the enemy queues a waypoint instead")


func _run() -> void:
	var view: Node = load("res://main.tscn").instantiate()
	root.add_child(view)
	await process_frame
	await process_frame
	view._on_start_skirmish_pressed()
	view.extension.call("skirmish_set_ai_enabled", false)
	view._set_selected(view._player_engineer_id(), true)
	view.target_camera_distance = 900.0
	view.camera_distance = 900.0
	for _frame in range(4):
		await process_frame
	var aim: Vector2 = view.get_viewport().get_visible_rect().size * Vector2(0.7, 0.55)
	_test_claim_and_demolish(view, aim)
	_test_delivery_airfield(view, aim)
	_test_fob(view, aim)
	_test_paradrop(view, aim)
	_test_recon(view, aim)
	_test_switching(view)
	_test_build(view)
	_test_road(view)
	_test_build_row(view)
	await _test_right_click_attack(view)
	view.queue_free()
	await process_frame
	# Order cues may still be in the audio mixer; quitting at once sometimes
	# reported their streams as leaked.
	var mixer_deadline := Time.get_ticks_msec() + 150
	while Time.get_ticks_msec() < mixer_deadline:
		await process_frame
	print("MOUSE_ORDERS checks=%d failures=%d" % [checks, failures])
	quit(1 if failures else 0)
