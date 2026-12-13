extends SceneTree
## A network match between two copies of the real playable view on this computer.
## This process hosts (side 0) and starts a second one that joins (side 1). Each
## plays its own side through the view's input handler: a move, a recon flight and
## a build. The lockstep session compares the whole state as it goes, so agreeing
## far enough means the two games never differed.

const WANTED_TICK := 240
const OUTPOST := 100
const LIMIT_MSEC := 90000

var checks := 0
var failures: Array[String] = []


func check(condition: bool, reason: String) -> void:
	checks += 1
	if not condition:
		failures.append(reason)


func _initialize() -> void:
	_run.call_deferred()


func _argument(name: String) -> String:
	for argument: String in OS.get_cmdline_user_args():
		if argument.begins_with(name + "="):
			return argument.trim_prefix(name + "=")
	return ""


func _mouse(view: Node, button: MouseButton, at: Vector2) -> void:
	for pressed in [true, false]:
		var event := InputEventMouseButton.new()
		event.button_index = button
		event.pressed = pressed
		event.position = at
		event.global_position = at
		view._unhandled_input(event)


func _position(view: Node, id: int) -> Vector2:
	var at: PackedFloat32Array = view.extension.call("get_unit_position", id)
	return Vector2(at[0], at[1])


func _screen_of(view: Node, ground: Vector2) -> Vector2:
	return view.camera.unproject_position(Vector3(ground.x, view._terrain_height_at(ground.x, ground.y), ground.y))


func _materials(view: Node, side: int) -> float:
	return float(view.extension.call("economy_get_tactical_resources", int(view.commander_ids.get(side, -1)))[0])


func _valid_site(view: Node, engineer_id: int) -> Vector2:
	var engineer := _position(view, engineer_id)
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


func _play(side: int) -> void:
	var view: Node = load("res://main.tscn").instantiate()
	root.add_child(view)
	var deadline := Time.get_ticks_msec() + LIMIT_MSEC
	while not view.match_started and Time.get_ticks_msec() < deadline:
		await process_frame
	check(view.match_started and view.network_match, "side %d: the view starts a network match" % side)
	if not (view.match_started and view.network_match):
		return
	check(view.local_side == side, "side %d: the view plays its own side" % side)
	view.target_camera_distance = 900.0
	view.camera_distance = 900.0
	var engineer := int(view.engineer_ids.get(side, -1))
	var stage := 0
	var start := Vector2.ZERO
	var goal := Vector2.ZERO
	var funds := 0.0
	var built_seen := false
	var status: Dictionary = {}
	while Time.get_ticks_msec() < deadline:
		await process_frame
		status = view.extension.call("net_status")
		var phase := String(status.get("phase", ""))
		var tick := int(status.get("tick", 0))
		if int(status.get("confirmed_tick", 0)) >= WANTED_TICK:
			break
		if phase not in ["connecting", "handshaking", "running"]:
			break
		if phase != "running":
			continue
		if stage == 0 and tick >= 20 + side * 5:
			stage = 1
			view._clear_selection()
			view._set_selected(engineer, true)
			start = _position(view, engineer)
			goal = start + Vector2(40.0 if side == 0 else -40.0, 0.0)
			_mouse(view, MOUSE_BUTTON_RIGHT, _screen_of(view, goal))
		elif stage == 1 and tick >= 80 + side * 5:
			stage = 2
			check(_position(view, engineer).distance_to(goal) < start.distance_to(goal) - 2.0, "side %d: its move order moves its engineer" % side)
			funds = _materials(view, side)
			var recon_type := -1
			for entry in view.extension.call("get_build_catalog", side):
				if bool(entry.get("flight_plan", false)):
					recon_type = int(entry.type)
					break
			view._begin_recon_targeting(recon_type)
			_mouse(view, MOUSE_BUTTON_RIGHT, _screen_of(view, start + Vector2(0.0, 150.0)))
			check(view.fuel_supply_status.contains("RECON FLIGHT ORDERED"), "side %d: a recon flight is reported as ordered: '%s'" % [side, view.fuel_supply_status])
		elif stage == 2 and tick >= 130 + side * 5:
			stage = 3
			check(_materials(view, side) < funds, "side %d: the recon plane was paid for after the network delay" % side)
			view._clear_selection()
			view._set_selected(engineer, true)
			var site := _valid_site(view, engineer)
			check(site != Vector2.INF, "side %d: a buildable site is on screen" % side)
			if site != Vector2.INF:
				view._begin_build_placement(OUTPOST)
				_mouse(view, MOUSE_BUTTON_RIGHT, site)
				check(not view.pending_build_order.is_empty(), "side %d: the build preview appears at once" % side)
		elif stage == 3 and tick >= 150 + side * 5:
			stage = 4
			built_seen = (view.extension.call("get_pending_builds", engineer) as Array).size() > 0 or view.placed_builds_seen > 0
			check(built_seen and not view.pending_build_order.is_empty(), "side %d: the build preview is still there once the simulation holds the order" % side)
	check(stage == 4, "side %d: all orders were given (stage %d)" % [side, stage])
	check(int(status.get("confirmed_tick", 0)) >= WANTED_TICK, "side %d: both games agreed through tick %d (%s at tick %d: %s)" % [
		side, WANTED_TICK, status.get("phase", ""), int(status.get("tick", 0)), status.get("message", "")])
	check(not view._is_unit_shown(int(view.engineer_ids.get(1 - side, -1))), "side %d: the other side's engineer stays hidden by fog" % side)
	# Keep ticking a moment so the other game can confirm too before the link closes.
	var linger := Time.get_ticks_msec() + 2000
	while Time.get_ticks_msec() < linger:
		await process_frame
	view.queue_free()
	await process_frame


func _run() -> void:
	var joining := not _argument("--join-report").is_empty()
	var report_path := _argument("--join-report")
	var child := -1
	if not joining:
		var port := 52000 + int(Time.get_unix_time_from_system()) % 1000
		report_path = OS.get_user_data_dir().path_join("netplay_view_join_%d.json" % OS.get_process_id())
		DirAccess.make_dir_recursive_absolute(OS.get_user_data_dir())
		OS.set_environment("RTS_NET_HOST", "")
		OS.set_environment("RTS_NET_JOIN", "127.0.0.1:%d" % port)
		child = OS.create_process(OS.get_executable_path(), ["--headless", "--path", ProjectSettings.globalize_path("res://"),
			"--script", "res://test_netplay_view.gd", "--", "--join-report=" + report_path])
		check(child > 0, "the joining game starts")
		OS.set_environment("RTS_NET_JOIN", "")
		OS.set_environment("RTS_NET_HOST", str(port))
	await _play(1 if joining else 0)
	if joining:
		var file := FileAccess.open(report_path, FileAccess.WRITE)
		file.store_string(JSON.stringify({"checks": checks, "failures": failures}))
		file.close()
		quit(0 if failures.is_empty() else 1)
		return
	var wait := Time.get_ticks_msec() + 20000
	while child > 0 and OS.is_process_running(child) and Time.get_ticks_msec() < wait:
		await process_frame
	if child > 0 and OS.is_process_running(child):
		OS.kill(child)
		failures.append("the joining game did not finish")
	var report: Variant = JSON.parse_string(FileAccess.get_file_as_string(report_path)) if FileAccess.file_exists(report_path) else null
	check(report is Dictionary, "the joining game reports its checks")
	if report is Dictionary:
		checks += int(report.checks)
		for reason in report.failures:
			failures.append(String(reason))
		DirAccess.remove_absolute(report_path)
	for reason in failures:
		push_error(reason)
	print("NETPLAY_VIEW checks=%d failures=%d" % [checks, failures.size()])
	quit(0 if failures.is_empty() else 1)
