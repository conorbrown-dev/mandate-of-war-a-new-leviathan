extends SceneTree

# A developer's way to try a network match from Godot, with no menu and no drawing: one process
# of the two. This machine only (127.0.0.1). Run it twice, from the repository root:
#
#   godot --headless --path godot/project --script res://demo_network_peer.gd -- --host=51300
#   godot --headless --path godot/project --script res://demo_network_peer.gd -- --join=51300
#
# Each builds the same scenario, attaches the network match, orders its own engineer about and
# prints how the match stands. It ends when both have agreed on the state at --ticks=N (default
# 200), exit code 0; if the match stops for any other reason it prints why, exit code 1.
# The playable view (main.gd) takes no part: it always plays side 0.

const VisualPack = preload("res://visual_pack_compatibility.gd")
# The tick after which this side gives each of its orders.
const ORDER_TICKS: Array[int] = [20, 60, 100]

var bridge: Object
var side := 0
var wanted_ticks := 200
var orders_given := 0
var orders_accepted := 0
var last_report := -1
var engineer := 0
var home := Vector2.ZERO


func _init() -> void:
	OS.set_environment("RTS_DATA_ROOT", ProjectSettings.globalize_path("res://../../data").simplify_path())
	var port := 0
	var hosting := false
	for argument: String in OS.get_cmdline_user_args():
		if argument.begins_with("--host="):
			hosting = true
			port = int(argument.trim_prefix("--host="))
		elif argument.begins_with("--join="):
			port = int(argument.trim_prefix("--join="))
			side = 1
		elif argument.begins_with("--ticks="):
			wanted_ticks = int(argument.trim_prefix("--ticks="))
	bridge = ClassDB.instantiate("RtsExtension") if ClassDB.class_exists("RtsExtension") else null
	if bridge == null or port <= 0:
		_finish(1, "usage: -- --host=PORT or -- --join=PORT (and build rts_gdextension first)")
		return
	var pack: Dictionary = VisualPack.handshake()
	bridge.call("set_expected_visual_pack", pack.pack_id, pack.pack_version, pack.sha256)
	# Both processes must build the same world; the handshake refuses any difference.
	var started: Dictionary = bridge.call("scenario_start", "broken_strait", 40, false)
	if not bool(started.get("ok", false)):
		_finish(1, "the scenario did not start: %s" % started.get("error", ""))
		return
	var manifest: Dictionary = bridge.call("world_manifest")
	engineer = int(manifest.sides[side].engineer)
	var problem: String = bridge.call("net_host" if hosting else "net_join", "127.0.0.1", port)
	if not problem.is_empty():
		_finish(1, problem)
		return
	print("NET_PEER player %d %s 127.0.0.1:%d" % [side, "hosting on" if hosting else "joining", port])


func _process(delta: float) -> bool:
	if bridge == null:
		return true
	bridge.call("advance", delta)
	var status: Dictionary = bridge.call("net_status")
	var phase := String(status.phase)
	var tick := int(status.tick)
	if phase == "running" and orders_given < ORDER_TICKS.size() and tick >= ORDER_TICKS[orders_given] + side * 5:
		_give_order()
	if tick / 40 != last_report:
		last_report = tick / 40
		print("NET_PEER player %d %s tick %d agreed through %d" % [side, phase, tick, int(status.confirmed_tick)])
	if int(status.confirmed_tick) >= wanted_ticks:
		_finish(0, "player %d agreed through tick %d; %d of %d orders accepted; speed locked %s" % [
			side, int(status.confirmed_tick), orders_accepted, orders_given,
			str(not bool(bridge.call("set_game_speed", 1.5)) and bool(bridge.call("is_multiplayer_session")))])
		return true
	if phase not in ["connecting", "handshaking", "running"]:
		_finish(1, "player %d stopped: %s: %s" % [side, phase, status.message])
		return true
	return false


func _give_order() -> void:
	if home == Vector2.ZERO:
		var position: Variant = bridge.call("get_unit_position", engineer)
		home = Vector2(position[0], position[1])
	var offset := Vector2(150.0 + 60.0 * orders_given, 120.0)
	var ids := PackedInt32Array([engineer])
	var accepted := 0
	if orders_given == 1:
		accepted = int(bridge.call("issue_stop_commands", ids, side))
	else:
		accepted = int(bridge.call("issue_move_commands", ids, side, home.x + offset.x, home.y + offset.y, 4.0))
	orders_accepted += accepted
	orders_given += 1


func _finish(code: int, message: String) -> void:
	print("NET_PEER %s" % message)
	if bridge != null:
		# Read what is still coming before the link closes with the bridge.
		for i in 20:
			OS.delay_msec(10)
			bridge.call("advance", 0.0001)
		bridge = null
	quit(code)
