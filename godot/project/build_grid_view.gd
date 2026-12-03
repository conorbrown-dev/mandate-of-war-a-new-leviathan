extends MeshInstance3D
## The build grid around the placement ghost: faint cell lines a few cells around the footprint,
## and the footprint's own cells outlined in the ghost's colour. The grid and the snapped site come
## from the bridge's get_structure_site; this only draws them.

## How many cells around the footprint the faint grid reaches.
const MARGIN_CELLS := 3
const LIFT_M := 0.6

var _key := ""
var _grid_material: StandardMaterial3D
var _outline_material: StandardMaterial3D


func _ready() -> void:
	mesh = ImmediateMesh.new()
	cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	_grid_material = _line_material(Color(1.0, 1.0, 1.0, 0.22))
	_outline_material = _line_material(Color(1.0, 0.42, 0.17, 0.95))
	visible = false


func _line_material(color: Color) -> StandardMaterial3D:
	var material := StandardMaterial3D.new()
	material.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	material.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	material.albedo_color = color
	material.no_depth_test = false
	return material


func hide_grid() -> void:
	visible = false
	_key = ""


## Draws the grid round `site` (a get_structure_site result) with the footprint outlined in `tint`.
func show_site(site: Dictionary, tint: Color, height_at: Callable) -> void:
	if not site.has("x") or float(site.get("cell", 0.0)) <= 0.0:
		hide_grid()
		return
	_outline_material.albedo_color = Color(tint.r, tint.g, tint.b, 0.95)
	visible = true
	var key := "%.3f:%.3f:%d:%d" % [float(site.x), float(site.y), int(site.cells_x), int(site.cells_y)]
	if key == _key:
		return
	_key = key
	var cell := float(site.cell)
	var half_x := float(site.footprint_x) * 0.5
	var half_y := float(site.footprint_y) * 0.5
	var west := float(site.x) - half_x
	var north := float(site.y) - half_y
	var cells_x := int(site.cells_x)
	var cells_y := int(site.cells_y)
	var immediate := mesh as ImmediateMesh
	immediate.clear_surfaces()
	# Faint lines from MARGIN_CELLS cells west and north of the footprint to as far east and south.
	immediate.surface_begin(Mesh.PRIMITIVE_LINES, _grid_material)
	for column in range(-MARGIN_CELLS, cells_x + MARGIN_CELLS + 1):
		var line_x := west + float(column) * cell
		_segment(immediate, Vector2(line_x, north - MARGIN_CELLS * cell), Vector2(line_x, north + (cells_y + MARGIN_CELLS) * cell), cell, height_at)
	for row in range(-MARGIN_CELLS, cells_y + MARGIN_CELLS + 1):
		var line_y := north + float(row) * cell
		_segment(immediate, Vector2(west - MARGIN_CELLS * cell, line_y), Vector2(west + (cells_x + MARGIN_CELLS) * cell, line_y), cell, height_at)
	immediate.surface_end()
	# The footprint's outline.
	immediate.surface_begin(Mesh.PRIMITIVE_LINES, _outline_material)
	var corners := [Vector2(west, north), Vector2(west + half_x * 2.0, north), Vector2(west + half_x * 2.0, north + half_y * 2.0), Vector2(west, north + half_y * 2.0)]
	for index in range(4):
		_segment(immediate, corners[index], corners[(index + 1) % 4], cell, height_at, LIFT_M + 0.3)
	immediate.surface_end()


## A line over the ground, a vertex a cell apart so it follows the terrain.
func _segment(immediate: ImmediateMesh, from: Vector2, to: Vector2, step: float, height_at: Callable, lift := LIFT_M) -> void:
	var length := from.distance_to(to)
	var pieces := maxi(1, ceili(length / maxf(step, 0.01)))
	var previous := Vector3(from.x, float(height_at.call(from.x, from.y)) + lift, from.y)
	for piece in range(1, pieces + 1):
		var at := from.lerp(to, float(piece) / float(pieces))
		var point := Vector3(at.x, float(height_at.call(at.x, at.y)) + lift, at.y)
		immediate.surface_add_vertex(previous)
		immediate.surface_add_vertex(point)
		previous = point


func drawn_key() -> String:
	return _key
