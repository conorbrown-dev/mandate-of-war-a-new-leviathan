extends SceneTree

## The unit shadow distance: the preference and its file, the panel (F4), and what
## it does to the lights in a real match.

const Prefs := preload("res://ui/graphics_prefs.gd")
const GraphicsSettingsScript := preload("res://ui/components/graphics_settings.gd")
const TEST_FILE := "user://graphics_test.cfg"

var checks := 0
var failures := 0


func check(condition: bool, message: String) -> void:
	checks += 1
	if not condition:
		failures += 1
		print("VALIDATION FAIL: %s" % message)


func _init() -> void:
	call_deferred("_run")


func _run() -> void:
	DirAccess.remove_absolute(TEST_FILE)
	_test_preference()
	await _test_panel()
	await _test_in_match()
	DirAccess.remove_absolute(TEST_FILE)
	print("GRAPHICS_SETTINGS checks=%d failures=%d" % [checks, failures])
	quit(1 if failures > 0 else 0)


func _test_preference() -> void:
	var prefs := Prefs.new()
	prefs.path = TEST_FILE
	check(prefs.unit_shadow_distance == 600.0, "unit shadows default to as far as models are drawn")
	check(prefs.units_cast_shadows_at(599.0) and not prefs.units_cast_shadows_at(600.0), "the default draws them below 600 m")
	prefs.set_unit_shadow_distance(260.0)
	check(prefs.unit_shadow_distance == 300.0, "a distance snaps to an option (%.0f)" % prefs.unit_shadow_distance)
	check(prefs.units_cast_shadows_at(299.0) and not prefs.units_cast_shadows_at(301.0), "shadows stop at the chosen distance")
	prefs.set_unit_shadow_distance(0.0)
	check(not prefs.units_cast_shadows_at(1.0), "off casts none, however close")
	prefs.set_unit_shadow_distance(NAN)
	check(prefs.unit_shadow_distance == 0.0, "a number that is no number changes nothing")
	prefs.set_unit_shadow_distance(100.0)
	check(prefs.save() == OK, "the choice saves")
	var again := Prefs.new()
	again.path = TEST_FILE
	again.load_saved()
	check(again.unit_shadow_distance == 100.0, "and comes back after a restart")
	var config := ConfigFile.new()
	config.set_value("shadows", "unit_distance", "far")
	config.save(TEST_FILE)
	again.load_saved()
	check(again.unit_shadow_distance == 100.0, "a damaged file is ignored")
	config.set_value("shadows", "unit_distance", 9000.0)
	config.save(TEST_FILE)
	again.load_saved()
	check(again.unit_shadow_distance == 600.0, "a distance past the last option becomes the last")
	check(not prefs.show_all_ranges, "range overlays for all units are off by default")
	prefs.show_all_ranges = true
	prefs.save()
	var third := Prefs.new()
	third.path = TEST_FILE
	third.load_saved()
	check(third.show_all_ranges, "the range overlay choice is kept")
	prefs.show_all_ranges = false
	prefs.set_unit_shadow_distance(600.0)
	prefs.save()
	check(Prefs.label_for(0.0) == "OFF" and Prefs.label_for(200.0) == "200 m", "options read as OFF or a distance")


func _test_panel() -> void:
	var panel: Control = GraphicsSettingsScript.new()
	panel.prefs.path = TEST_FILE
	root.add_child(panel)
	await process_frame
	check(not panel.visible, "the panel starts closed")
	check(panel.shadow_picker.item_count == Prefs.UNIT_SHADOW_DISTANCES.size(), "every option is offered")
	check(panel.shadow_picker.selected == Prefs.UNIT_SHADOW_DISTANCES.find(600.0), "it shows the saved choice")
	var changes := [0]
	panel.changed.connect(func() -> void: changes[0] += 1)
	panel.shadow_picker.item_selected.emit(2)
	check(panel.prefs.unit_shadow_distance == 200.0 and changes[0] == 1, "picking an option sets it and says so")
	var reread := Prefs.new()
	reread.path = TEST_FILE
	reread.load_saved()
	check(reread.unit_shadow_distance == 200.0, "and keeps it")
	panel.toggle()
	check(panel.visible, "the panel opens")
	var close: Button = panel.find_child("CloseGraphics", true, false)
	close.pressed.emit()
	check(not panel.visible, "Close shuts it")
	panel.find_child("RestoreGraphicsDefaults", true, false).pressed.emit()
	check(panel.prefs.unit_shadow_distance == 600.0 and panel.shadow_picker.selected == Prefs.UNIT_SHADOW_DISTANCES.size() - 1, "Restore defaults goes back to 600 m")
	panel.queue_free()


func _test_in_match() -> void:
	var view: Node3D = load("res://main.tscn").instantiate()
	root.add_child(view)
	await process_frame
	view.graphics_settings.prefs.path = TEST_FILE
	view._on_start_skirmish_pressed()
	view.set_process(false)
	var units: int = int(UnitVisualRoot.MODEL_LAYER) | int(UnitVisualRoot.AIRCRAFT_LAYER)
	view.camera_distance = 100.0
	view._update_shadows()
	check(view.battlefield_light.shadow_caster_mask & units == units, "by default units cast shadows when the camera is close")
	view.graphics_settings.select_unit_shadow_distance(200.0)
	var cases := [[100.0, true], [199.0, true], [250.0, false], [590.0, false]]
	for entry in cases:
		view.camera_distance = entry[0]
		view._update_shadows()
		var casting: bool = view.battlefield_light.shadow_caster_mask & units == units
		check(casting == entry[1], "at %.0f m with a 200 m limit units %s" % [entry[0], "cast" if entry[1] else "do not cast"])
		check(view.battlefield_light.shadow_enabled, "the lights still shadow buildings and scenery at %.0f m" % entry[0])
		check((view.battlefield_light.shadow_caster_mask & ~units) == (0xFFFFF & ~units), "other layers keep casting at %.0f m" % entry[0])
	view.graphics_settings.select_unit_shadow_distance(0.0)
	view.camera_distance = 20.0
	view._update_shadows()
	check(view.battlefield_light.shadow_caster_mask & units == 0 and view.moon_light.shadow_caster_mask & units == 0, "off: no unit casts, close or not, by sun or moon")
	view.graphics_settings.select_unit_shadow_distance(600.0)
	view.camera_distance = 650.0
	view._update_shadows()
	check(not view.battlefield_light.shadow_enabled, "past 600 m no light shadows at all, as before")
	view.camera_distance = 300.0
	view._update_shadows()
	check(view.battlefield_light.shadow_enabled and view.battlefield_light.shadow_caster_mask & units == units, "back inside, units cast again")
	_test_ranges_in_match(view)
	view.queue_free()


## Off, only selected units have outlines; on, all of the player's have them.
func _test_ranges_in_match(view: Node3D) -> void:
	view.graphics_settings.select_show_all_ranges(false)
	view._clear_selection()
	check(view._ranged_unit_ids().is_empty() and view._collect_range_envelopes().is_empty(), "with the setting off and nothing selected, no unit shows ranges")
	var unit: int = -1
	for id in view.player_entity_ids:
		if view.prototype_visual_views.has(id):
			unit = id
			break
	view._set_selected(unit, true)
	view._sync_unit_transforms()
	check(view._ranged_unit_ids().keys() == [unit], "the selected unit alone has ranges")
	var circles := 0
	for list: Array in view._collect_range_envelopes().values():
		check(list.size() == 1, "one circle of each kind, the selected unit's")
		circles += list.size()
	check(circles > 0, "the selected unit's ranges are collected")
	var wrapper: Node3D = view.prototype_visual_views[unit]
	wrapper.set_ranges_airborne(true)
	wrapper.apply_simulation_transform(wrapper.global_transform)
	check(wrapper.get_node("VisibilityHex").visible, "a selected aircraft draws its own rings")
	view._set_selected(unit, false)
	view._collect_range_envelopes()
	wrapper.apply_simulation_transform(wrapper.global_transform)
	check(not wrapper.get_node("VisibilityHex").visible, "and drops them when deselected")
	wrapper.set_ranges_airborne(false)
	view.graphics_settings.select_show_all_ranges(true)
	check(view._ranged_unit_ids().size() == view.player_entity_ids.size(), "with the setting on, every unit of the player has ranges")
	view.graphics_settings.select_show_all_ranges(false)
