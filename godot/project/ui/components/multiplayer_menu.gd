class_name MultiplayerMenu
extends Control
## The multiplayer screens: host or join, the lobby, loading, and why a lobby or a
## match ended. It shows what the lobby says and sends this player's choices; it
## decides nothing about the match.

## The lobby has started: build the world from `status` and attach the match.
signal match_ready(status: Dictionary)
## The player backed out to the main menu.
signal closed
## The player left the "ended" screen of a match that had started.
signal back_to_menu_requested

const ButtonComponent = preload("res://ui/components/mandate_button.gd")
const PanelComponent = preload("res://ui/components/mandate_panel.gd")
const Tokens = preload("res://ui/theme/ui_tokens.gd")
const MapScale = preload("res://map_scale.gd")

const DEFAULT_PORT := 51300
## Shown name and the ticks between giving an order and it happening (20 a second).
const DELAY_CHOICES := [["LOW (0.10 S)", 2], ["NORMAL (0.15 S)", 3], ["HIGH (0.30 S)", 6], ["VERY HIGH (0.50 S)", 10]]
const SAFETY_NOTE := "Play only with people you trust: the connection is not encrypted and does not check who joins."

## The native bridge; set before the menu is opened.
var extension: Object
## Where the player's name and last address are remembered.
var settings_path := "user://multiplayer.cfg"
var page := ""

var _pages := {}
var _eyebrow: Label
var _name_edit: LineEdit
var _host_port: LineEdit
var _local_only: CheckBox
var _join_address: LineEdit
var _join_port: LineEdit
var _host_button: Button
var _join_button: Button
var _setup_error: Label
var _share_row: HBoxContainer
var _share_label: Label
var _share_text := ""
var _players: Label
var _map_picker: OptionButton
var _delay_picker: OptionButton
var _lobby_status: Label
var _ready_button: Button
var _start_button: Button
var _loading_label: Label
var _ended_title: Label
var _ended_detail: Label
var _ended_back: Button
var _in_match := false
var _announced := false


func _ready() -> void:
	theme = preload("res://ui/theme/mandate_theme.tres")
	mouse_filter = Control.MOUSE_FILTER_STOP
	var backdrop := ColorRect.new()
	backdrop.color = Tokens.SURFACE_SCRIM
	backdrop.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	add_child(backdrop)
	var center := CenterContainer.new()
	center.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	add_child(center)
	var panel := PanelComponent.new()
	panel.surface = "modal"
	panel.custom_minimum_size = Vector2(720, 0)
	center.add_child(panel)
	var margin := MarginContainer.new()
	for side in ["left", "right", "top", "bottom"]:
		margin.add_theme_constant_override("margin_" + side, Tokens.SPACE_XL)
	panel.add_child(margin)
	var column := VBoxContainer.new()
	column.add_theme_constant_override("separation", Tokens.SPACE_MD)
	margin.add_child(column)
	_eyebrow = _label(column, "MULTIPLAYER", "EyebrowLabel")
	_build_setup(_page(column, "setup"))
	_build_lobby(_page(column, "lobby"))
	_build_loading(_page(column, "loading"))
	_build_ended(_page(column, "ended"))
	_load_remembered()
	visible = false


func _page(parent: Control, key: String) -> VBoxContainer:
	var box := VBoxContainer.new()
	box.name = key.capitalize()
	box.add_theme_constant_override("separation", Tokens.SPACE_SM)
	parent.add_child(box)
	_pages[key] = box
	return box


func _label(parent: Control, text: String, variation := "") -> Label:
	var label := Label.new()
	label.text = text
	if not variation.is_empty():
		label.theme_type_variation = variation
	label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	parent.add_child(label)
	return label


func _row(parent: Control) -> HBoxContainer:
	var row := HBoxContainer.new()
	row.add_theme_constant_override("separation", Tokens.SPACE_SM)
	parent.add_child(row)
	return row


func _button(parent: Control, node_name: String, text: String, variant: String, action: Callable) -> Button:
	var button := ButtonComponent.new()
	button.name = node_name
	button.text = text
	button.variant = variant
	button.custom_minimum_size = Vector2(150, 44)
	button.pressed.connect(action)
	parent.add_child(button)
	return button


func _edit(parent: Control, node_name: String, placeholder: String, width: float, limit: int) -> LineEdit:
	var edit := LineEdit.new()
	edit.name = node_name
	edit.placeholder_text = placeholder
	edit.custom_minimum_size = Vector2(width, 36)
	edit.max_length = limit
	parent.add_child(edit)
	return edit


func _build_setup(box: VBoxContainer) -> void:
	var name_row := _row(box)
	_label(name_row, "YOUR NAME").autowrap_mode = TextServer.AUTOWRAP_OFF
	_name_edit = _edit(name_row, "PlayerName", "Commander", 260, 24)
	_name_edit.text_changed.connect(func(_text): _check_fields())
	box.add_child(HSeparator.new())
	_label(box, "HOST A GAME", "SectionHeading")
	var host_row := _row(box)
	_label(host_row, "PORT").autowrap_mode = TextServer.AUTOWRAP_OFF
	_host_port = _edit(host_row, "HostPort", "51300", 100, 5)
	_host_port.text_changed.connect(func(_text): _check_fields())
	_local_only = CheckBox.new()
	_local_only.name = "LocalOnly"
	_local_only.text = "This computer only (to try two copies here)"
	host_row.add_child(_local_only)
	_host_button = _button(host_row, "Host", "HOST", "primary", _host)
	box.add_child(HSeparator.new())
	_label(box, "JOIN A GAME", "SectionHeading")
	var join_row := _row(box)
	_label(join_row, "HOST'S ADDRESS").autowrap_mode = TextServer.AUTOWRAP_OFF
	_join_address = _edit(join_row, "JoinAddress", "192.168.1.20", 220, 100)
	_join_address.text_changed.connect(func(_text): _check_fields())
	_label(join_row, "PORT").autowrap_mode = TextServer.AUTOWRAP_OFF
	_join_port = _edit(join_row, "JoinPort", "51300", 100, 5)
	_join_port.text_changed.connect(func(_text): _check_fields())
	_join_button = _button(join_row, "Join", "JOIN", "primary", _join)
	box.add_child(HSeparator.new())
	_setup_error = _label(box, "")
	_setup_error.name = "SetupError"
	_setup_error.add_theme_color_override("font_color", Tokens.DANGER)
	_label(box, SAFETY_NOTE, "MutedLabel")
	var footer := _row(box)
	footer.alignment = BoxContainer.ALIGNMENT_END
	_button(footer, "Back", "BACK", "ghost", close)


func _build_lobby(box: VBoxContainer) -> void:
	_share_row = _row(box)
	_share_label = _label(_share_row, "")
	_share_label.name = "ShareAddress"
	_share_label.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_button(_share_row, "Copy", "COPY", "secondary", func(): DisplayServer.clipboard_set(_share_text))
	box.add_child(HSeparator.new())
	_label(box, "PLAYERS", "SectionHeading")
	_players = _label(box, "")
	_players.name = "Players"
	box.add_child(HSeparator.new())
	_label(box, "MATCH SETTINGS", "SectionHeading")
	_label(box, "Scenario: Broken Strait. The host plays the western side and the other player the eastern.", "MutedLabel")
	var settings_row := _row(box)
	_label(settings_row, "MAP SIZE").autowrap_mode = TextServer.AUTOWRAP_OFF
	_map_picker = OptionButton.new()
	_map_picker.name = "MapSize"
	for km: int in MapScale.SIZES_KM:
		_map_picker.add_item("%d km x %d km" % [km, km], km)
	_map_picker.item_selected.connect(func(_index): _send_settings())
	settings_row.add_child(_map_picker)
	_label(settings_row, "ORDER DELAY").autowrap_mode = TextServer.AUTOWRAP_OFF
	_delay_picker = OptionButton.new()
	_delay_picker.name = "Delay"
	_delay_picker.tooltip_text = "How long after you give an order it happens, for both players. Raise it if the match stutters."
	for choice in DELAY_CHOICES:
		_delay_picker.add_item(choice[0], choice[1])
	_delay_picker.item_selected.connect(func(_index): _send_settings())
	settings_row.add_child(_delay_picker)
	box.add_child(HSeparator.new())
	_lobby_status = _label(box, "")
	_lobby_status.name = "LobbyStatus"
	var footer := _row(box)
	footer.alignment = BoxContainer.ALIGNMENT_END
	_button(footer, "Leave", "LEAVE", "ghost", _leave_lobby)
	_ready_button = _button(footer, "Ready", "READY", "secondary", _toggle_ready)
	_start_button = _button(footer, "Start", "START MATCH", "primary", func(): extension.call("lobby_start"))


func _build_loading(box: VBoxContainer) -> void:
	_loading_label = _label(box, "", "SectionHeading")
	_loading_label.name = "Loading"


func _build_ended(box: VBoxContainer) -> void:
	_ended_title = _label(box, "", "SectionHeading")
	_ended_title.name = "EndedTitle"
	_ended_detail = _label(box, "", "MutedLabel")
	_ended_detail.name = "EndedDetail"
	var footer := _row(box)
	footer.alignment = BoxContainer.ALIGNMENT_END
	_ended_back = _button(footer, "BackToMenu", "BACK TO MENU", "primary", _leave_ended)


func _show_page(key: String) -> void:
	page = key
	for other in _pages:
		(_pages[other] as Control).visible = other == key
	visible = true


func open() -> void:
	_in_match = false
	_announced = false
	_eyebrow.text = "MULTIPLAYER"
	_setup_error.text = ""
	_show_page("setup")
	_check_fields()


func close() -> void:
	if extension != null:
		extension.call("lobby_leave")
	visible = false
	page = ""
	closed.emit()


static func port_from(text: String) -> int:
	var trimmed := text.strip_edges()
	if not trimmed.is_valid_int():
		return -1
	var port := int(trimmed)
	return port if port >= 1 and port <= 65535 else -1


## The name as the lobby accepts it: trimmed, at most 24 bytes, never empty.
static func clean_name(text: String) -> String:
	var result := ""
	for character in text.strip_edges():
		var code := character.unicode_at(0)
		if code < 32 or (code >= 127 and code < 160):
			continue
		if (result + character).to_utf8_buffer().size() > 24:
			break
		result += character
	return result if not result.is_empty() else "Commander"


## This computer's addresses another computer could use: home network and VPN ones.
static func shareable_addresses(all: PackedStringArray) -> PackedStringArray:
	var result := PackedStringArray()
	for address in all:
		if address.contains(":") or address.begins_with("127.") or address.begins_with("169.254.") or address == "0.0.0.0":
			continue
		result.append(address)
	return result


func _check_fields() -> void:
	_host_button.disabled = port_from(_host_port.text) < 0
	_join_button.disabled = port_from(_join_port.text) < 0 or _join_address.text.strip_edges().is_empty()


func _load_remembered() -> void:
	var config := ConfigFile.new()
	config.load(settings_path)
	_name_edit.text = str(config.get_value("player", "name", ""))
	_host_port.text = str(config.get_value("host", "port", DEFAULT_PORT))
	_join_address.text = str(config.get_value("join", "address", ""))
	_join_port.text = str(config.get_value("join", "port", DEFAULT_PORT))


func _remember() -> void:
	var config := ConfigFile.new()
	config.load(settings_path)
	config.set_value("player", "name", _name_edit.text.strip_edges())
	config.set_value("host", "port", port_from(_host_port.text))
	config.set_value("join", "address", _join_address.text.strip_edges())
	config.set_value("join", "port", port_from(_join_port.text))
	config.save(settings_path)


func _host() -> void:
	var port := port_from(_host_port.text)
	if port < 0:
		return
	_remember()
	var local := _local_only.button_pressed
	var problem := String(extension.call("lobby_host", "127.0.0.1" if local else "", port, clean_name(_name_edit.text),
		MapScale.DEFAULT_SIZE_KM, 3))
	if not problem.is_empty():
		_setup_error.text = "Could not host: %s. Another program may be using that port." % problem
		return
	var addresses := PackedStringArray(["127.0.0.1"]) if local else shareable_addresses(IP.get_local_addresses())
	_share_text = "%s : %d" % [addresses[0] if not addresses.is_empty() else "your address", port]
	_share_label.text = "GIVE THE OTHER PLAYER:  %s" % _share_text
	if addresses.size() > 1:
		_share_label.text += "\nOther addresses of this computer: %s" % ", ".join(addresses.slice(1))
	_share_text = addresses[0] if not addresses.is_empty() else ""
	if not local:
		_share_label.text += "\nIf Windows asks whether to let the game use the network, allow it on private networks."
	_enter_lobby()


func _join() -> void:
	var port := port_from(_join_port.text)
	var address := _join_address.text.strip_edges()
	if port < 0 or address.is_empty():
		return
	_remember()
	var problem := String(extension.call("lobby_join", address, port, clean_name(_name_edit.text)))
	if not problem.is_empty():
		_setup_error.text = "Could not join: %s. Check the address." % problem
		return
	_enter_lobby()


func _enter_lobby() -> void:
	_announced = false
	_show_page("lobby")
	refresh()


func _send_settings() -> void:
	extension.call("lobby_set_settings", _map_picker.get_selected_id(), _delay_picker.get_selected_id())
	refresh()


func _toggle_ready() -> void:
	var status: Dictionary = extension.call("lobby_status")
	extension.call("lobby_set_ready", not bool(status.get("ready", false)))
	refresh()


func _leave_lobby() -> void:
	extension.call("lobby_leave")
	open()


func _leave_ended() -> void:
	if _in_match:
		back_to_menu_requested.emit()
	else:
		_leave_lobby()


func _process(delta: float) -> void:
	if visible and page == "lobby" and extension != null:
		extension.call("lobby_update", delta)
		refresh()


## Shows what the lobby says now.
func refresh() -> void:
	if page != "lobby":
		return
	var status: Dictionary = extension.call("lobby_status")
	if not bool(status.get("active", false)):
		return
	var state := String(status.state)
	if state == "closed":
		show_ended(lobby_end_sentence(String(status.end), bool(status.is_host)), String(status.message), false)
		return
	if state == "started":
		if not _announced:
			_announced = true
			show_loading("BUILDING THE MAP...")
			match_ready.emit(status)
		return
	var host := bool(status.is_host)
	var open_lobby := state == "open"
	_share_row.visible = host
	var peer := String(status.peer_name)
	var mine := "%s (you%s)   %s" % [status.name, ", host" if host else "", "READY" if status.ready else "not ready"]
	var theirs := "Waiting for a player..." if host else "Connecting to the host..."
	if not peer.is_empty():
		theirs = "%s%s   %s" % [peer, "" if host else " (host)", "READY" if status.peer_ready else "not ready"]
	_players.text = (mine + "\n" + theirs) if host else (theirs + "\n" + mine)
	if bool(status.has_settings):
		_map_picker.select(_map_picker.get_item_index(int(status.map_size_km)))
		_delay_picker.select(_delay_picker.get_item_index(int(status.input_delay_ticks)))
	_map_picker.disabled = not host or state == "starting"
	_delay_picker.disabled = not host or state == "starting"
	_ready_button.disabled = not open_lobby or not bool(status.has_settings)
	_ready_button.text = "NOT READY" if status.ready else "READY"
	_start_button.visible = host
	_start_button.disabled = not bool(status.can_start)
	if open_lobby:
		if not status.ready:
			_lobby_status.text = "Press READY when you are happy with the settings."
		elif not status.peer_ready:
			_lobby_status.text = "Waiting for %s to be ready." % peer
		else:
			_lobby_status.text = "Both ready. Press START MATCH." if host else "Both ready. Waiting for the host to start."
	else:
		var waiting := String(status.message)
		_lobby_status.text = waiting.left(1).to_upper() + waiting.substr(1)


func show_loading(text: String) -> void:
	_loading_label.text = text
	_show_page("loading")


## Why it is over, in plain words first. `in_match` sends BACK TO MENU to the game.
func show_ended(sentence: String, detail: String, in_match: bool) -> void:
	_in_match = in_match
	_eyebrow.text = "MATCH ENDED" if in_match else "MULTIPLAYER"
	_ended_title.text = sentence
	_ended_detail.text = "Details: %s" % detail if not detail.is_empty() else ""
	_show_page("ended")
	_ended_back.grab_focus.call_deferred()


static func lobby_end_sentence(end: String, host: bool) -> String:
	match end:
		"refused":
			return "Your two games are different versions. Both players need the same copy of the game."
		"left":
			return "The other player left the lobby." if host else "The host closed the lobby."
		"timed_out":
			return "Couldn't connect, or the other player stopped responding. Check the address, the port and the host's firewall."
		"disconnected":
			return "The connection was lost."
		_:
			return "The lobby couldn't continue."


## The plain sentence for a match that stopped, from net_status's phase.
static func match_end_sentence(phase: String, ever_ran: bool) -> String:
	match phase:
		"refused":
			return "Your game and the other player's don't match."
		"desynced":
			return "The two games stopped matching, so the match has ended."
		"timed_out":
			return "The other player stopped responding." if ever_ran else "Couldn't connect to the other player."
		"disconnected":
			return "The connection was lost, or the other player left."
		_:
			return "The match couldn't continue."
