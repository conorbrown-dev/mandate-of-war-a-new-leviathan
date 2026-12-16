extends Control
## Graphics choices that trade looks for speed. Reachable before, during and
## after a match; the match keeps running.
const Prefs := preload("res://ui/graphics_prefs.gd")
const PanelComponent := preload("res://ui/components/mandate_panel.gd")
const Action := preload("res://ui/components/mandate_button.gd")
const Tokens := preload("res://ui/theme/ui_tokens.gd")

signal changed

var prefs: RefCounted = Prefs.new()
var shadow_picker: OptionButton
var ranges_toggle: CheckBox
var _previous_focus: WeakRef
var _status: Label


func _ready() -> void:
	theme = preload("res://ui/theme/mandate_theme.tres")
	set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	prefs.load_saved()
	var backdrop := ColorRect.new()
	backdrop.color = Tokens.SURFACE_SCRIM
	backdrop.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	add_child(backdrop)
	var center := CenterContainer.new()
	center.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	center.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(center)
	var panel := PanelComponent.new()
	panel.surface = "modal"
	panel.rail_color = Tokens.ACCENT
	panel.custom_minimum_size.x = 560
	center.add_child(panel)
	var margin := MarginContainer.new()
	for side in ["left", "right", "top", "bottom"]:
		margin.add_theme_constant_override("margin_" + side, Tokens.SPACE_XL)
	panel.add_child(margin)
	var column := VBoxContainer.new()
	column.add_theme_constant_override("separation", Tokens.SPACE_MD)
	margin.add_child(column)
	var title := Label.new()
	title.text = "GRAPHICS"
	title.theme_type_variation = "MajorHeading"
	column.add_child(title)
	var hint := Label.new()
	hint.text = "Changes apply immediately and are kept. The match plays the same at every setting."
	hint.theme_type_variation = "BodyLabel"
	hint.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	column.add_child(hint)
	var row := HBoxContainer.new()
	row.add_theme_constant_override("separation", Tokens.SPACE_MD)
	column.add_child(row)
	var caption := Label.new()
	caption.text = "UNIT SHADOWS"
	caption.custom_minimum_size.x = 140
	caption.theme_type_variation = "CommandLabel"
	row.add_child(caption)
	shadow_picker = OptionButton.new()
	shadow_picker.name = "UnitShadowDistance"
	shadow_picker.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	shadow_picker.tooltip_text = "Units cast shadows while the camera is closer than this. Off, or a short distance, makes big battles faster."
	for metres: float in Prefs.UNIT_SHADOW_DISTANCES:
		shadow_picker.add_item(Prefs.label_for(metres))
	row.add_child(shadow_picker)
	shadow_picker.item_selected.connect(_on_shadow_selected)
	var detail := Label.new()
	detail.text = "Units cast shadows only while the camera is closer than the distance chosen. Shadows on buildings and scenery are unchanged."
	detail.theme_type_variation = "CaptionLabel"
	detail.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	column.add_child(detail)
	ranges_toggle = CheckBox.new()
	ranges_toggle.name = "AllUnitRanges"
	ranges_toggle.text = "RANGE OVERLAYS FOR ALL YOUR UNITS"
	ranges_toggle.tooltip_text = "Off: only selected units show their sight, radar and weapon ranges."
	column.add_child(ranges_toggle)
	ranges_toggle.toggled.connect(select_show_all_ranges)
	_status = Label.new()
	_status.theme_type_variation = "CaptionLabel"
	column.add_child(_status)
	var footer := HBoxContainer.new()
	footer.alignment = BoxContainer.ALIGNMENT_END
	footer.add_theme_constant_override("separation", Tokens.SPACE_SM)
	column.add_child(footer)
	var reset := Action.new()
	reset.name = "RestoreGraphicsDefaults"
	reset.text = "RESTORE DEFAULTS"
	reset.variant = "ghost"
	reset.pressed.connect(func() -> void:
		select_unit_shadow_distance(Prefs.DEFAULT_UNIT_SHADOW_DISTANCE)
		select_show_all_ranges(false))
	footer.add_child(reset)
	var close := Action.new()
	close.name = "CloseGraphics"
	close.text = "CLOSE  [F4 / ESC]"
	close.variant = "secondary"
	close.pressed.connect(dismiss)
	footer.add_child(close)
	_sync_picker()
	visible = false


## Chooses a distance as the player would; 0 is off.
func select_unit_shadow_distance(metres: float) -> void:
	prefs.set_unit_shadow_distance(metres)
	_sync_picker()
	_status.text = "" if prefs.save() == OK else "Could not save graphics preferences."
	changed.emit()


func select_show_all_ranges(shown: bool) -> void:
	prefs.show_all_ranges = shown
	_sync_picker()
	_status.text = "" if prefs.save() == OK else "Could not save graphics preferences."
	changed.emit()


func toggle() -> void:
	if visible:
		dismiss()
		return
	var focused := get_viewport().gui_get_focus_owner()
	_previous_focus = weakref(focused) if focused != null else null
	_sync_picker()
	visible = true
	shadow_picker.grab_focus()


func dismiss() -> void:
	visible = false
	var focused: Control = _previous_focus.get_ref() if _previous_focus != null else null
	if is_instance_valid(focused) and focused.is_visible_in_tree():
		focused.grab_focus()
	else:
		get_viewport().gui_release_focus()


func _on_shadow_selected(index: int) -> void:
	select_unit_shadow_distance(Prefs.UNIT_SHADOW_DISTANCES[index])


func _sync_picker() -> void:
	ranges_toggle.set_pressed_no_signal(prefs.show_all_ranges)
	shadow_picker.select(Prefs.UNIT_SHADOW_DISTANCES.find(prefs.unit_shadow_distance))


func _input(event: InputEvent) -> void:
	if visible and event is InputEventKey and event.pressed and not event.echo and not event.ctrl_pressed and not event.meta_pressed and not event.alt_pressed and event.keycode in [KEY_F4, KEY_ESCAPE]:
		dismiss()
		get_viewport().set_input_as_handled()
