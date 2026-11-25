extends "res://demo_reel.gd"
## Scripted gameplay demo for the infantry formations (issue #34): a company, a
## brigade and a division stand side by side, move out together, meet an enemy
## brigade, company and tanks, and thin as they take losses. Records like the
## main demo reel:
##   RTS_AUTO_START_SKIRMISH=1 godot --path godot/project --resolution 1920x1080 \
##     --fixed-fps 30 --write-movie infantry.avi --script res://demo_infantry.gd
## DEMO_STILLS=<folder> saves one still per shot instead of needing a movie.

const UnitCatalogScript := preload("res://unit_catalog.gd")

var summary: Label


func _infantry_type(faction: String, echelon: String) -> int:
	for unit_type in UnitCatalogScript.units():
		var data: Dictionary = UnitCatalogScript.units()[unit_type]
		if String(data.get("faction", "")) == faction and String(data.get("echelon", "")) == echelon:
			return int(unit_type)
	return -1


func _spawn(unit_type: int, faction: int, at: Vector2) -> int:
	var id := int(extension.call("create_unit_with_type", at.x, at.y, unit_type, faction))
	view.call("_sync_new_entities")
	return id


# "12 / 120 soldiers" style readout for a formation, from native hit points.
func _soldiers(id: int) -> String:
	var unit_type := int(view.entity_unit_types.get(id, -1))
	var total := int(UnitCatalogScript.units().get(unit_type, {}).get("soldiers", 0))
	if view.removed_entity_ids.has(id):
		return "0 / %d" % total
	var health: Array = extension.call("get_unit_health", id)
	if health.size() < 2 or float(health[1]) <= 0.0:
		return "? / %d" % total
	return "%d / %d" % [int(round(float(health[0]) / float(health[1]) * total)), total]


func _status(ids: Array) -> String:
	var parts: PackedStringArray = []
	for id in ids:
		var unit_type := int(view.entity_unit_types.get(id, -1))
		parts.append("%s %s" % [String(UnitCatalogScript.units().get(unit_type, {}).get("echelon", "unit")).to_upper(), _soldiers(int(id))])
	return "   ·   ".join(parts)


func _run() -> void:
	view = load("res://main.tscn").instantiate()
	root.add_child(view)
	var layer := CanvasLayer.new()
	layer.layer = 50
	caption = Label.new()
	caption.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	caption.add_theme_font_size_override("font_size", 34)
	caption.add_theme_color_override("font_color", Color(0.95, 0.97, 0.92))
	caption.add_theme_color_override("font_outline_color", Color(0.0, 0.0, 0.0, 0.85))
	caption.add_theme_constant_override("outline_size", 10)
	caption.set_anchors_and_offsets_preset(Control.PRESET_CENTER_BOTTOM)
	caption.offset_top = -170.0
	caption.offset_bottom = -120.0
	caption.offset_left = -900.0
	caption.offset_right = 900.0
	layer.add_child(caption)
	summary = Label.new()
	summary.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	summary.add_theme_font_size_override("font_size", 26)
	summary.add_theme_color_override("font_color", Color(0.75, 0.95, 0.8))
	summary.add_theme_color_override("font_outline_color", Color(0.0, 0.0, 0.0, 0.85))
	summary.add_theme_constant_override("outline_size", 8)
	summary.set_anchors_and_offsets_preset(Control.PRESET_CENTER_BOTTOM)
	summary.offset_top = -110.0
	summary.offset_bottom = -70.0
	summary.offset_left = -900.0
	summary.offset_right = 900.0
	layer.add_child(summary)
	var card := ColorRect.new()
	card.color = Color(0.02, 0.03, 0.03)
	card.set_anchors_preset(Control.PRESET_FULL_RECT)
	var title := Label.new()
	title.text = "MANDATE OF WAR\n\nINFANTRY FORMATIONS\ncompany  ·  brigade  ·  division"
	title.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	title.vertical_alignment = VERTICAL_ALIGNMENT_CENTER
	title.add_theme_font_size_override("font_size", 40)
	title.add_theme_color_override("font_color", Color(0.85, 0.9, 0.82))
	title.set_anchors_preset(Control.PRESET_FULL_RECT)
	card.add_child(title)
	layer.add_child(card)
	root.add_child(layer)
	for _frame in range(900):
		await process_frame
		if view.match_started and view.terrain_vegetation != null and not view.terrain_vegetation.building:
			break
	create_tween().tween_property(card, "modulate:a", 0.0, 1.2)
	extension = view.extension
	extension.call("skirmish_set_ai_enabled", false)
	if view.fog_view != null:
		view.fog_view.visible = false
	view.call("_clear_selection")
	view.call("_update_hud")

	var company := _spawn(_infantry_type("ELITE_PRECISION", "company"), 0, Vector2(-11900.0, 330.0))
	var brigade := _spawn(_infantry_type("ELITE_PRECISION", "brigade"), 0, Vector2(-11900.0, 420.0))
	var division := _spawn(_infantry_type("ELITE_PRECISION", "division"), 0, Vector2(-11900.0, 540.0))
	var ours := [company, brigade, division]
	print("DEMO infantry ids company=%d brigade=%d division=%d" % ours)
	var middle := _ground(Vector2(-11900.0, 440.0))

	# 1. The three echelons side by side.
	_caption("Infantry fight as formations, not single soldiers")
	summary.text = _status(ours)
	await _hold(7.0, _ground(Vector2(-11900.0, 330.0)), middle, 260.0, 340.0, 1.1, 1.5)

	# 2. A company close up: 120 soldiers drawn as 12 figures.
	_caption("A company: 120 soldiers, drawn as 12 figures of ten")
	await _hold(5.0, _ground(Vector2(-11900.0, 330.0)), _ground(Vector2(-11900.0, 330.0)), 60.0, 45.0, 1.0, 1.7)

	# 3. A brigade.
	_caption("A brigade: 3,000 soldiers")
	await _hold(5.0, _ground(Vector2(-11900.0, 420.0)), _ground(Vector2(-11900.0, 420.0)), 110.0, 90.0, 1.7, 1.2)

	# 4. A division, selected, with its soldier count in the panel.
	view.call("_clear_selection")
	view.call("_set_selected", division, true)
	view.call("_update_hud")
	_caption("A division: 12,000 soldiers. Select it to read what is left")
	await _hold(6.0, _ground(Vector2(-11900.0, 540.0)), _ground(Vector2(-11900.0, 540.0)), 170.0, 130.0, 1.2, 0.7)
	view.call("_clear_selection")
	view.call("_update_hud")

	# 5. The enemy is waiting 600 m east: a brigade, a company and four tanks.
	var enemy_brigade := _spawn(_infantry_type("MASS_WARFARE", "brigade"), 1, Vector2(-11250.0, 440.0))
	var enemy_company := _spawn(_infantry_type("MASS_WARFARE", "company"), 1, Vector2(-11250.0, 360.0))
	var enemy_tanks := _spawn_group(3, 1, Vector2(-11200.0, 520.0), 2, 2, 22.0)
	var enemy: Array = [enemy_brigade, enemy_company]
	view.call("_clear_selection")
	extension.call("issue_move_commands", PackedInt32Array(ours), 0, -11340.0, 440.0, 60.0)
	_caption("All three move out together toward the enemy")
	summary.text = _status(ours)
	await _hold(9.0, middle, middle, 260.0, 300.0, 1.5, 1.9, 6, func(): return _centroid(ours))

	# 6. The firefight.
	_caption("Casualties thin the figures, and a thinner formation hits softer")
	var follow := func(): return _centroid(ours + enemy)
	for second in range(8):
		summary.text = "OURS  " + _status(ours) + "\nENEMY  " + _status(enemy)
		await _hold(2.0, view.camera_target, view.camera_target, 190.0, 150.0, 1.9, 2.3, 3, follow)
	summary.text = "OURS  " + _status(ours) + "\nENEMY  " + _status(enemy)
	print("DEMO fight ours=%s enemy=%s tanks_left=%d" % [_status(ours), _status(enemy), _alive(enemy_tanks)])

	# 7. The strategic map: APP-6 infantry symbols with unit-size marks.
	_caption("Zoomed out: infantry symbols carry unit-size marks")
	summary.text = ""
	await _hold(7.0, view.camera_target, _ground(Vector2(-11600.0, 440.0)), 300.0, 2600.0, 2.3, 0.0, 1)
	caption.text = ""
	await _hold(1.5, view.camera_target, view.camera_target, 2600.0, 2600.0, 0.0, 0.0)
	print("DEMO done")
	quit(0)
