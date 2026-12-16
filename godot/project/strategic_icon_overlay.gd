class_name StrategicIconOverlay
extends Control

const UnitCatalog := preload("res://unit_catalog.gd")

## Screen-space strategic markers. These are deliberately independent from the
## 3D unit meshes so they remain a fixed, legible size at full-map zoom.

const STRATEGIC_ZOOM_DISTANCE := 600.0
# Gap between the top of a unit as drawn and the centre of its icon.
const ICON_LIFT_PIXELS := 30.0
# Aircraft drawn at least this high get a drop line to the ground beneath them.
const DROP_LINE_MIN_HEIGHT := 60.0
const LAST_KNOWN_COLOR := Color("#ff8a6b")
const LAST_KNOWN_MERGE_PIXELS := 42.0
const LAST_KNOWN_FADE_SECONDS := 180.0
const NatoMapSymbolScript := preload("res://nato_map_symbol.gd")
const SymbolAtlas := preload("res://strategic_symbol_atlas.gd")
# Resource sites, marked at every zoom. Owner colours are the APP-6 friendly and
# hostile fills, with amber for a site last seen unclaimed.
const RESOURCE_UNCLAIMED_FILL := Color("#ffd27a")
const RESOURCE_ICON_OFFSET := Vector2(0.0, -20.0)
var match_view: Node3D
# What the last _draw put on screen, for contracts: one entry per marker.
var last_unit_symbols: Array[Dictionary]:
	get = _unit_symbols
var last_resource_markers: Array[Dictionary] = []
var last_power_markers: Array[Dictionary] = []
# One canvas item per unit, in entity order. A unit's marker is drawn once and
# then only moved: issuing its draw calls from script every frame is slow.
var _unit_markers := {}
# Markers draw their pieces from one texture, so the renderer can batch them.
var _atlas: SymbolAtlas = SymbolAtlas.new()
var _marker_material := CanvasItemMaterial.new()
# How many times a unit marker has been drawn, for contracts.
var unit_marker_draws := 0


## A unit's drop line, leader, dot and APP-6 symbol, drawn around its anchor.
class UnitMarker:
	extends Node2D
	var overlay: Control
	var atlas: SymbolAtlas
	var unit_type := -1
	var hostile := false
	var faction_color := Color.WHITE
	var radius_pixels := -1.0
	# The ground point under a high aircraft, from the anchor; INF for none.
	var below := Vector2.INF
	var symbol: Dictionary = {}
	var used := false
	var entity_id := -1
	var icon_center := Vector2.ZERO

	func _draw() -> void:
		overlay.unit_marker_draws += 1
		var half := Vector2(SymbolAtlas.CELL, SymbolAtlas.CELL) * 0.5
		var dot := atlas.region(SymbolAtlas.DOT_CELL)
		if below != Vector2.INF:
			var drop_color := _premultiplied(Color(faction_color, 0.45))
			_line(below, Vector2(0.0, radius_pixels * 0.3), 1.0, drop_color)
			var spot := half * (2.5 / SymbolAtlas.DOT_RADIUS)
			draw_texture_rect_region(atlas.get_texture(), Rect2(below - spot, spot * 2.0), dot, drop_color)
		var icon_center := Vector2(0.0, -(radius_pixels + ICON_LIFT_PIXELS))
		var leader_color := Color("#b8bec0")
		leader_color.a = 0.82
		_line(Vector2(0.0, -radius_pixels), icon_center + Vector2(0.0, 7.0), 1.5, _premultiplied(leader_color))
		draw_texture_rect_region(atlas.get_texture(), Rect2(-half, half * 2.0), dot, _premultiplied(faction_color))
		var cell := atlas.symbol_cell(unit_type, hostile)
		# On a whole device pixel, or the symbol's own lines are smeared.
		var corner := ((position + icon_center - half) * atlas.pixel_scale).round() / atlas.pixel_scale - position
		draw_texture_rect_region(atlas.get_texture(), Rect2(corner, half * 2.0), atlas.region(cell))

	func _line(from: Vector2, to: Vector2, width: float, color: Color) -> void:
		var along := to - from
		var across := SymbolAtlas.CELL * width / SymbolAtlas.LINE_WIDTH
		draw_set_transform(from, along.angle() - PI * 0.5)
		draw_texture_rect_region(atlas.get_texture(), Rect2(-across * 0.5, 0.0, across, along.length()), atlas.line_region(), color)
		draw_set_transform(Vector2.ZERO)

	static func _premultiplied(color: Color) -> Color:
		return Color(color.r * color.a, color.g * color.a, color.b * color.a, color.a)

	func present(type: int, is_hostile: bool, color: Color, anchor: Vector2, radius: float, ground_below: Vector2) -> void:
		used = true
		position = anchor
		# Steps too small to see, so a panning camera does not redraw every unit.
		radius = snappedf(radius, 0.25)
		if ground_below != Vector2.INF:
			ground_below = ground_below.snappedf(0.5)
		if type == unit_type and is_hostile == hostile and color == faction_color and radius == radius_pixels and ground_below == below:
			return
		unit_type = type
		hostile = is_hostile
		faction_color = color
		radius_pixels = radius
		below = ground_below
		symbol = NatoMapSymbolScript.describe(type, is_hostile)
		queue_redraw()


func _ready() -> void:
	mouse_filter = Control.MOUSE_FILTER_IGNORE
	_marker_material.blend_mode = CanvasItemMaterial.BLEND_MODE_PREMULT_ALPHA
	add_child(_atlas)


func _process(_delta: float) -> void:
	queue_redraw()


func _draw() -> void:
	for marker: UnitMarker in _unit_markers.values():
		marker.used = false
	_draw_markers()
	# Only a unit placed in this pass stays on screen: one that left sight, the
	# viewport or the strategic zoom disappears at once.
	for marker: UnitMarker in _unit_markers.values():
		marker.visible = marker.used


func _draw_markers() -> void:
	if match_view == null or not match_view.match_started:
		return
	var camera: Camera3D = match_view.camera
	var viewport_bounds := Rect2(Vector2.ZERO, size)
	last_resource_markers.clear()
	_draw_resource_markers(camera, viewport_bounds)
	last_power_markers.clear()
	_draw_power_markers(camera, viewport_bounds)
	_draw_last_known(camera, viewport_bounds)
	_draw_radar_contacts(camera, viewport_bounds)
	if match_view.camera_distance < STRATEGIC_ZOOM_DISTANCE:
		return
	_atlas.set_pixel_scale(get_viewport().get_final_transform().get_scale().x)
	for entity_id in match_view.entity_ids:
		# Made for every unit, shown or not, so marker order is entity order.
		var marker: UnitMarker = _unit_markers.get(entity_id)
		if marker == null:
			marker = UnitMarker.new()
			marker.overlay = self
			marker.atlas = _atlas
			marker.material = _marker_material
			marker.visible = false
			add_child(marker)
			_unit_markers[entity_id] = marker
		if not match_view._is_unit_shown(entity_id):
			continue
		var instance_index := int(match_view.entity_to_instance.get(entity_id, -1))
		if instance_index < 0 or instance_index * 2 + 1 >= match_view.unit_positions.size():
			continue
		var placement := marker_placement(entity_id, camera)
		var world: Vector3 = placement.world
		if camera.is_position_behind(world):
			continue
		var anchor: Vector2 = placement.anchor
		if not viewport_bounds.grow(30.0).has_point(anchor):
			continue
		# An aircraft high above the ground gets a faint drop line to the point
		# beneath it, so its height and ground position both read at a glance.
		var below := Vector2.INF
		var unit_type := int(match_view.entity_unit_types.get(entity_id, 0))
		var ground_y := world.y
		if match_view._is_aircraft_type(unit_type):
			ground_y = match_view._terrain_height_at(world.x, world.z)
		if world.y - ground_y > DROP_LINE_MIN_HEIGHT:
			var ground_point := Vector3(world.x, ground_y, world.z)
			if not camera.is_position_behind(ground_point):
				below = camera.unproject_position(ground_point) - anchor
		marker.entity_id = entity_id
		marker.icon_center = placement.icon_center
		marker.present(unit_type, match_view.ai_entity_ids.has(entity_id),
			match_view.entity_base_colors.get(entity_id, Color.WHITE), anchor, float(placement.radius_pixels), below)


# Put together only when a contract asks: a list a frame for every unit is slow.
func _unit_symbols() -> Array[Dictionary]:
	var symbols: Array[Dictionary] = []
	for marker: UnitMarker in _unit_markers.values():
		if marker.used:
			var symbol := marker.symbol.duplicate()
			symbol["entity_id"] = marker.entity_id
			symbol["center"] = marker.icon_center
			symbols.append(symbol)
	return symbols


## Entities whose unit marker is on screen, for contracts.
func visible_unit_markers() -> Array:
	return _unit_markers.keys().filter(func(id: int): return _unit_markers[id].visible)


## The icon sits above the unit as drawn, never on it: ICON_LIFT_PIXELS clear of
## the top of the unit's drawn size on screen, joined to it by a leader line.
func marker_placement(entity_id: int, camera: Camera3D) -> Dictionary:
	var world: Vector3 = match_view._unit_overlay_anchor(entity_id)
	var anchor := camera.unproject_position(world)
	var radius_pixels := 0.0
	var wrapper = match_view.prototype_visual_views.get(entity_id)
	if wrapper != null and wrapper.has_method("drawn_radius"):
		var top := world + camera.global_basis.y * float(wrapper.drawn_radius())
		if not camera.is_position_behind(top):
			radius_pixels = camera.unproject_position(top).distance_to(anchor)
	var lift := radius_pixels + ICON_LIFT_PIXELS
	return {"world": world, "anchor": anchor, "radius_pixels": radius_pixels, "icon_center": anchor + Vector2(0.0, -lift)}


func _draw_radar_contacts(camera: Camera3D, viewport_bounds: Rect2) -> void:
	var contacts: PackedFloat32Array = match_view.radar_contacts
	var occupied: Dictionary = {}
	for index in range(0, contacts.size()-1, 2):
		var x := contacts[index]
		var z := contacts[index+1]
		var world := Vector3(x, float(match_view._terrain_height_at(x,z))+5.0, z)
		if camera.is_position_behind(world):
			continue
		var center := camera.unproject_position(world)
		if not viewport_bounds.grow(20.0).has_point(center):
			continue
		var bucket := Vector2i(center / LAST_KNOWN_MERGE_PIXELS)
		if occupied.has(bucket):
			continue
		occupied[bucket] = true
		var points := _regular_points(center, 10.0, 6)
		points.append(points[0])
		draw_polyline(points, Color("#a04dff"), 1.5, true)
		draw_string(ThemeDB.fallback_font, center+Vector2(-3,5), "?", HORIZONTAL_ALIGNMENT_LEFT, -1, 13, Color("#a04dff"))


# Enemies that dropped out of sight, drawn at every zoom. Marks that would overlap
# on screen merge into one with a count, keeping the newest age.
func _draw_last_known(camera: Camera3D, viewport_bounds: Rect2) -> void:
	var contacts: PackedFloat32Array = match_view.last_known_contacts
	var merged: Dictionary = {}
	for index in range(0, contacts.size() - 3, 4):
		var world_x := contacts[index]
		var world_z := contacts[index + 1]
		var world := Vector3(world_x, float(match_view._terrain_height_at(world_x, world_z)) + 5.0, world_z)
		if camera.is_position_behind(world):
			continue
		var anchor := camera.unproject_position(world)
		if not viewport_bounds.grow(30.0).has_point(anchor):
			continue
		var key := Vector2i(anchor / LAST_KNOWN_MERGE_PIXELS)
		var entry: Dictionary = merged.get(key, {"anchor": anchor, "age": contacts[index + 2], "count": 0})
		entry.age = minf(float(entry.age), contacts[index + 2])
		entry.count = int(entry.count) + 1
		merged[key] = entry
	var font: Font = preload("res://ui/theme/mandate_fonts.gd").label()
	for entry in merged.values():
		var center: Vector2 = entry.anchor
		var age := float(entry.age)
		var color := LAST_KNOWN_COLOR
		color.a = lerpf(0.95, 0.4, clampf(age / LAST_KNOWN_FADE_SECONDS, 0.0, 1.0))
		var ring := _regular_points(center, 12.0, 4, 0.0)
		ring.append(ring[0])
		draw_polyline(ring, color, 1.5, true)
		draw_string(font, center + Vector2(-3.0, 5.0), "?", HORIZONTAL_ALIGNMENT_LEFT, -1, 13, color)
		var label := "%ds" % int(age) if age < 60.0 else "%dm" % int(age / 60.0)
		if int(entry.count) > 1:
			label = "%d · %s" % [int(entry.count), label]
		draw_string(font, center + Vector2(15.0, 4.0), label, HORIZONTAL_ALIGNMENT_LEFT, -1, 11, color)


## Sites appear only after scouting. Their marker and last-seen owner persist
## when sight is lost; hidden ownership changes never leak through the map.
func resource_markers(camera: Camera3D, viewport_bounds: Rect2) -> Array[Dictionary]:
	var markers: Array[Dictionary] = []
	for site: Dictionary in match_view.material_site_state.values():
		if bool(site.get("destroyed", false)) or not bool(site.get("discovered", false)):
			continue
		_append_resource_marker(markers, site, "materials", camera, viewport_bounds)
	for site: Dictionary in match_view.fuel_depot_state.values():
		if not bool(site.get("discovered", false)):
			continue
		_append_resource_marker(markers, site, "fuel", camera, viewport_bounds)
	return markers


func _append_resource_marker(markers: Array[Dictionary], site: Dictionary, kind: String, camera: Camera3D, viewport_bounds: Rect2) -> void:
	var position: Vector2 = site.position
	var world := Vector3(position.x, float(match_view._terrain_height_at(position.x, position.y)) + 3.0, position.y)
	if camera.is_position_behind(world):
		return
	var anchor := camera.unproject_position(world)
	if not viewport_bounds.grow(30.0).has_point(anchor):
		return
	var known_owner := int(site.get("known_owner", -1))
	var affiliation := "unclaimed" if known_owner < 0 else ("friendly" if known_owner == match_view.local_side else "hostile")
	markers.append({
		"id": int(site.id), "kind": kind, "site_kind": String(site.get("kind", "materials")),
		"known_owner": known_owner, "affiliation": affiliation,
		"anchor": anchor, "center": anchor + RESOURCE_ICON_OFFSET,
	})


func _draw_resource_markers(camera: Camera3D, viewport_bounds: Rect2) -> void:
	var font: Font = preload("res://ui/theme/mandate_fonts.gd").label()
	for marker in resource_markers(camera, viewport_bounds):
		var anchor: Vector2 = marker.anchor
		var center: Vector2 = marker.center
		var fill: Color = RESOURCE_UNCLAIMED_FILL
		if marker.affiliation == "friendly":
			fill = NatoMapSymbolScript.FRIENDLY_FILL
		elif marker.affiliation == "hostile":
			fill = NatoMapSymbolScript.HOSTILE_FILL
		var ink := NatoMapSymbolScript.LINE_COLOR
		draw_line(anchor, center + Vector2(0.0, 9.0), Color(0.0, 0.0, 0.0, 0.7), 1.5, true)
		draw_circle(anchor, 2.5, fill)
		var outline: PackedVector2Array
		if marker.kind == "fuel":
			# Round badge with a fuel drop (POL).
			outline = _regular_points(center, 10.0, 20)
			draw_colored_polygon(outline, fill)
			draw_circle(center + Vector2(0.0, 2.0), 4.2, ink)
			draw_colored_polygon(PackedVector2Array([center + Vector2(0.0, -7.0), center + Vector2(3.9, 0.6), center + Vector2(-3.9, 0.6)]), ink)
		else:
			# Square badge with stacked ingots (Materials).
			outline = _rect_points(center, Vector2(19.0, 19.0))
			draw_colored_polygon(outline, fill)
			draw_rect(Rect2(center + Vector2(-6.5, 1.0), Vector2(13.0, 4.5)), ink)
			draw_rect(Rect2(center + Vector2(-4.0, -5.0), Vector2(8.0, 4.5)), ink)
		outline.append(outline[0])
		draw_polyline(outline, Color(0.0, 0.0, 0.0, 0.55), 3.2, true)
		draw_polyline(outline, ink, 1.6, true)
		var label := "FUEL" if marker.kind == "fuel" else "MATERIALS"
		if marker.site_kind == "military":
			label = "FUEL MIL"
		var extent := font.get_string_size(label, HORIZONTAL_ALIGNMENT_LEFT, -1, 10)
		var text_at := center + Vector2(-extent.x * 0.5, -14.0)
		draw_string_outline(font, text_at, label, HORIZONTAL_ALIGNMENT_LEFT, -1, 10, 3, Color(0.0, 0.0, 0.0, 0.8))
		draw_string(font, text_at, label, HORIZONTAL_ALIGNMENT_LEFT, -1, 10, fill)
		last_resource_markers.append(marker)


## Power stations the player's side knows of, with the holder last seen.
func power_markers(camera: Camera3D, viewport_bounds: Rect2) -> Array[Dictionary]:
	var markers: Array[Dictionary] = []
	var grid: Node3D = match_view.power_grid_view
	if grid == null or not grid.active:
		return markers
	for node: Dictionary in grid.nodes.values():
		if int(node.kind) != 0 or not bool(node.discovered):
			continue
		_append_resource_marker(markers, {"id": int(node.id), "position": node.position, "kind": "power_station",
			"known_owner": int(node.known_owner)}, "power", camera, viewport_bounds)
	return markers


func _draw_power_markers(camera: Camera3D, viewport_bounds: Rect2) -> void:
	var font: Font = preload("res://ui/theme/mandate_fonts.gd").label()
	for marker in power_markers(camera, viewport_bounds):
		var anchor: Vector2 = marker.anchor
		var center: Vector2 = marker.center
		var fill: Color = RESOURCE_UNCLAIMED_FILL
		if marker.affiliation == "friendly":
			fill = NatoMapSymbolScript.FRIENDLY_FILL
		elif marker.affiliation == "hostile":
			fill = NatoMapSymbolScript.HOSTILE_FILL
		var ink := NatoMapSymbolScript.LINE_COLOR
		draw_line(anchor, center + Vector2(0.0, 11.0), Color(0.0, 0.0, 0.0, 0.7), 1.5, true)
		draw_circle(anchor, 2.5, fill)
		# Diamond badge with a lightning bolt.
		var outline := _regular_points(center, 12.0, 4)
		draw_colored_polygon(outline, fill)
		draw_colored_polygon(PackedVector2Array([
			center + Vector2(1.8, -7.0), center + Vector2(-3.6, 1.0), center + Vector2(-0.4, 1.0),
			center + Vector2(-1.8, 7.0), center + Vector2(3.6, -1.2), center + Vector2(0.4, -1.2)]), ink)
		outline.append(outline[0])
		draw_polyline(outline, Color(0.0, 0.0, 0.0, 0.55), 3.2, true)
		draw_polyline(outline, ink, 1.6, true)
		var label := "POWER"
		var extent := font.get_string_size(label, HORIZONTAL_ALIGNMENT_LEFT, -1, 10)
		var text_at := center + Vector2(-extent.x * 0.5, -16.0)
		draw_string_outline(font, text_at, label, HORIZONTAL_ALIGNMENT_LEFT, -1, 10, 3, Color(0.0, 0.0, 0.0, 0.8))
		draw_string(font, text_at, label, HORIZONTAL_ALIGNMENT_LEFT, -1, 10, fill)
		last_power_markers.append(marker)


func _draw_polygon(points: PackedVector2Array, fill: Color, outline: Color) -> void:
	draw_colored_polygon(points, fill)
	var closed := PackedVector2Array(points)
	closed.append(points[0])
	draw_polyline(closed, outline, 1.5, true)


func _regular_points(center: Vector2, radius: float, sides: int, rotation := -PI * 0.5) -> PackedVector2Array:
	var points := PackedVector2Array()
	for index in range(sides):
		var angle := rotation + TAU * float(index) / float(sides)
		points.append(center + Vector2(cos(angle), sin(angle)) * radius)
	return points


func _rect_points(center: Vector2, extent: Vector2) -> PackedVector2Array:
	return PackedVector2Array([
		center + Vector2(-extent.x * 0.5, -extent.y * 0.5),
		center + Vector2(extent.x * 0.5, -extent.y * 0.5),
		center + Vector2(extent.x * 0.5, extent.y * 0.5),
		center + Vector2(-extent.x * 0.5, extent.y * 0.5),
	])
