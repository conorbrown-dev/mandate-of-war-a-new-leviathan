extends SceneTree
## Multiplayer through the screens, as two people would use them, in two copies of the
## game on this computer: MULTIPLAYER, host and join, the host changes the map and the
## order delay, both press READY, the host starts, both play, one leaves and the other
## is told. Buttons are pressed through their own signals.

const MenuScript = preload("res://ui/components/multiplayer_menu.gd")
const WANTED_TICK := 120
const LIMIT_MSEC := 100000

var checks := 0
var failures: Array[String] = []
var joining := false


func check(condition: bool, reason: String) -> void:
	checks += 1
	if not condition:
		failures.append(("joiner: " if joining else "host: ") + reason)


func _initialize() -> void:
	_run.call_deferred()


func _argument(name: String) -> String:
	for argument: String in OS.get_cmdline_user_args():
		if argument.begins_with(name + "="):
			return argument.trim_prefix(name + "=")
	return ""


func _press(menu: Node, button_name: String) -> void:
	var button := menu.find_child(button_name, true, false) as Button
	check(button != null and not button.disabled and button.is_visible_in_tree(), "the %s button can be pressed" % button_name)
	if button != null and not button.disabled:
		button.pressed.emit()


func _control(menu: Node, node_name: String) -> Control:
	return menu.find_child(node_name, true, false) as Control


func _until(condition: Callable, what: String, limit := 30000) -> bool:
	var deadline := Time.get_ticks_msec() + limit
	while Time.get_ticks_msec() < deadline:
		if condition.call():
			return true
		await process_frame
	check(false, "waited too long: " + what)
	return false


func _position(view: Node, id: int) -> Vector2:
	var at: PackedFloat32Array = view.extension.call("get_unit_position", id)
	return Vector2(at[0], at[1])


func _right_click_ground(view: Node, ground: Vector2) -> void:
	var at: Vector2 = view.camera.unproject_position(Vector3(ground.x, view._terrain_height_at(ground.x, ground.y), ground.y))
	for pressed in [true, false]:
		var event := InputEventMouseButton.new()
		event.button_index = MOUSE_BUTTON_RIGHT
		event.pressed = pressed
		event.position = at
		event.global_position = at
		view._unhandled_input(event)


func _test_helpers() -> void:
	check(MenuScript.port_from(" 51300 ") == 51300 and MenuScript.port_from("0") == -1 and MenuScript.port_from("70000") == -1 and MenuScript.port_from("x") == -1, "ports are checked")
	check(MenuScript.clean_name("  Ana\t ") == "Ana" and MenuScript.clean_name("   ") == "Commander", "names are tidied")
	check(MenuScript.clean_name("é".repeat(40)).to_utf8_buffer().size() == 24, "a long name is cut to what the lobby accepts")
	check(MenuScript.shareable_addresses(PackedStringArray(["127.0.0.1", "::1", "169.254.3.4", "192.168.1.20", "100.64.0.7", "fe80::1"])) == PackedStringArray(["192.168.1.20", "100.64.0.7"]), "only addresses another computer can use are offered")
	for phase in ["refused", "desynced", "timed_out", "disconnected", "failed"]:
		var sentence: String = MenuScript.match_end_sentence(phase, true)
		check(not sentence.is_empty() and not sentence.to_lower().contains("victory") and not sentence.to_lower().contains("defeat"), "%s has a plain sentence that claims no winner" % phase)


func _play(port: int, report_started: Callable) -> void:
	var view: Node = load("res://main.tscn").instantiate()
	root.add_child(view)
	await process_frame
	await process_frame
	check(view.multiplayer_button != null and view.multiplayer_button.is_visible_in_tree(), "the main menu has a MULTIPLAYER button")
	view.multiplayer_button.pressed.emit()
	var menu: Control = view.multiplayer_menu
	check(menu.visible and menu.page == "setup", "it opens the host and join screen")
	(_control(menu, "PlayerName") as LineEdit).text = "Ben" if joining else "Ana"
	if joining:
		(_control(menu, "JoinAddress") as LineEdit).text = ""
		menu._check_fields()
		check((_control(menu, "Join") as Button).disabled, "JOIN needs an address")
		(_control(menu, "JoinAddress") as LineEdit).text = "127.0.0.1"
		(_control(menu, "JoinPort") as LineEdit).text = str(port)
		menu._check_fields()
		_press(menu, "Join")
	else:
		(_control(menu, "HostPort") as LineEdit).text = str(port)
		(_control(menu, "LocalOnly") as CheckBox).button_pressed = true
		menu._check_fields()
		_press(menu, "Host")
		report_started.call()
		check((_control(menu, "ShareAddress") as Label).text.contains("127.0.0.1 : %d" % port), "the host sees the address to share")
	check(menu.page == "lobby", "the lobby opens: %s %s" % [menu.page, (_control(menu, "SetupError") as Label).text])
	var status := func() -> Dictionary: return view.extension.call("lobby_status")
	if not await _until(func(): return String(status.call().get("state", "")) == "open" and bool(status.call().get("has_settings", false)), "both players in the lobby"):
		return
	var other := "Ana" if joining else "Ben"
	await process_frame
	check((_control(menu, "Players") as Label).text.contains(other), "the other player is listed: %s" % (_control(menu, "Players") as Label).text)
	var map := _control(menu, "MapSize") as OptionButton
	var delay := _control(menu, "Delay") as OptionButton
	if joining:
		check(map.disabled and delay.disabled and not (_control(menu, "Start") as Button).visible, "only the host changes settings or starts")
	else:
		check((_control(menu, "Start") as Button).disabled, "START waits for both to be ready")
		map.select(map.get_item_index(10))
		map.item_selected.emit(map.selected)
		delay.select(delay.get_item_index(6))
		delay.item_selected.emit(delay.selected)
	if not await _until(func(): return int(status.call().get("map_size_km", 0)) == 10 and int(status.call().get("input_delay_ticks", 0)) == 6, "the host's settings"):
		return
	await process_frame
	check(map.get_selected_id() == 10 and delay.get_selected_id() == 6, "both screens show the host's settings")
	_press(menu, "Ready")
	if not joining:
		if not await _until(func(): return bool(status.call().get("can_start", false)), "both ready"):
			return
		await process_frame
		_press(menu, "Start")
	if not await _until(func(): return view.match_started and view.network_match and not menu.visible, "the match to load", 60000):
		check(false, "menu page %s: %s %s" % [menu.page, (_control(menu, "EndedTitle") as Label).text, (_control(menu, "EndedDetail") as Label).text])
		return
	var side := 1 if joining else 0
	check(view.local_side == side and view.map_size_km == 10 and view.network_delay_ticks == 6, "each plays its side on the lobby's map and delay")
	var net := func() -> Dictionary: return view.extension.call("net_status")
	if not await _until(func(): return String(net.call().phase) == "running" and int(net.call().tick) >= 20, "the match to run", 60000):
		check(false, str(net.call()))
		return
	view.target_camera_distance = 900.0
	view.camera_distance = 900.0
	await process_frame
	await process_frame
	var engineer := int(view.engineer_ids.get(side, -1))
	view._clear_selection()
	view._set_selected(engineer, true)
	var start := _position(view, engineer)
	var goal := start + Vector2(-40.0 if joining else 40.0, 0.0)
	_right_click_ground(view, goal)
	await _until(func(): return int(net.call().confirmed_tick) >= WANTED_TICK or String(net.call().phase) != "running", "both games to agree")
	check(int(net.call().confirmed_tick) >= WANTED_TICK, "both games agreed through tick %d: %s" % [WANTED_TICK, net.call()])
	check(_position(view, engineer).distance_to(goal) < start.distance_to(goal) - 2.0, "its order moved its engineer")
	if joining:
		# Let the host confirm too, then leave.
		var linger := Time.get_ticks_msec() + 2000
		while Time.get_ticks_msec() < linger:
			await process_frame
		view.extension.call("net_leave")
	else:
		if await _until(func(): return menu.visible and menu.page == "ended", "the host to be told the other player left"):
			var title := (_control(menu, "EndedTitle") as Label).text
			check(title == "The connection was lost, or the other player left.", "in plain words: %s" % title)
			check((_control(menu, "BackToMenu") as Button).is_visible_in_tree(), "with a way back to the menu")
	view.queue_free()
	await process_frame


func _run() -> void:
	joining = not _argument("--join-report").is_empty()
	var report_path := _argument("--join-report")
	var port := int(_argument("--port"))
	if joining:
		await _play(port, Callable())
		var file := FileAccess.open(report_path, FileAccess.WRITE)
		file.store_string(JSON.stringify({"checks": checks, "failures": failures}))
		file.close()
		quit(0 if failures.is_empty() else 1)
		return
	_test_helpers()
	port = 53000 + int(Time.get_unix_time_from_system()) % 1000
	DirAccess.make_dir_recursive_absolute(OS.get_user_data_dir())
	report_path = OS.get_user_data_dir().path_join("multiplayer_menu_join_%d.json" % OS.get_process_id())
	var child := [-1]
	await _play(port, func():
		child[0] = OS.create_process(OS.get_executable_path(), ["--headless", "--path", ProjectSettings.globalize_path("res://"),
			"--script", "res://test_multiplayer_menu.gd", "--", "--join-report=" + report_path, "--port=%d" % port]))
	var wait := Time.get_ticks_msec() + 20000
	while child[0] > 0 and OS.is_process_running(child[0]) and Time.get_ticks_msec() < wait:
		await process_frame
	if child[0] > 0 and OS.is_process_running(child[0]):
		OS.kill(child[0])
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
	var mixer_deadline := Time.get_ticks_msec() + 150
	while Time.get_ticks_msec() < mixer_deadline:
		await process_frame
	print("MULTIPLAYER_MENU checks=%d failures=%d" % [checks, failures.size()])
	quit(0 if failures.is_empty() else 1)
