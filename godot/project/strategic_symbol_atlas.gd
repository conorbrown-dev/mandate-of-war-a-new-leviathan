extends SubViewport

## The pieces of the unit markers, rasterized once into one texture. A marker then
## draws textured rectangles, which the renderer batches across units; drawing
## each unit's symbol as vectors cost a draw call for every line and polygon.
## The texture holds premultiplied alpha.

const NatoMapSymbolScript := preload("res://nato_map_symbol.gd")

# One cell, in canvas units. A symbol, with its echelon marks and staff, fits.
const CELL := 48
const COLUMNS := 8
const DOT_RADIUS := 2.0
const LINE_WIDTH := 1.5
# The first two cells hold the white dot and line; symbols follow.
const DOT_CELL := 0
const LINE_CELL := 1

var font: Font
# Device pixels per canvas unit, so the symbols stay sharp on a stretched window.
var pixel_scale := 1.0
var _cells := {}
var _root := Node2D.new()


class Painter:
	extends Node2D
	var cell := 0
	var unit_type := -1
	var hostile := false
	var font: Font

	func _draw() -> void:
		var center := Vector2(CELL, CELL) * 0.5
		if cell == DOT_CELL:
			draw_circle(center, DOT_RADIUS, Color.WHITE, true, -1.0, true)
		elif cell == LINE_CELL:
			draw_line(Vector2(center.x, 0.0), Vector2(center.x, CELL), Color.WHITE, LINE_WIDTH, true)
		else:
			NatoMapSymbolScript.draw(self, center, unit_type, hostile, font)


func _init() -> void:
	transparent_bg = true
	disable_3d = true
	gui_disable_input = true
	add_child(_root)
	_add_painter(DOT_CELL, -1, false)
	_add_painter(LINE_CELL, -1, false)


## Call before drawing: rasterizes everything again if the window scale changed.
func set_pixel_scale(value: float) -> void:
	if not is_equal_approx(value, pixel_scale):
		pixel_scale = value
		_render()


## The cell holding one unit type's symbol, added on first use.
func symbol_cell(unit_type: int, hostile: bool) -> int:
	var key := unit_type * 2 + int(hostile)
	var cell: int = _cells.get(key, -1)
	if cell < 0:
		cell = LINE_CELL + 1 + _cells.size()
		_cells[key] = cell
		_add_painter(cell, unit_type, hostile)
	return cell


## The part of the texture that holds a cell.
func region(cell: int) -> Rect2:
	return Rect2(Vector2(cell % COLUMNS, cell / COLUMNS) * CELL * pixel_scale, Vector2(CELL, CELL) * pixel_scale)


## A stretch of the line cell away from its ends, to scale to any length.
func line_region() -> Rect2:
	var cell := region(LINE_CELL)
	return Rect2(cell.position + Vector2(0.0, cell.size.y * 0.25), Vector2(cell.size.x, cell.size.y * 0.5))


func _add_painter(cell: int, unit_type: int, hostile: bool) -> void:
	var painter := Painter.new()
	painter.cell = cell
	painter.unit_type = unit_type
	painter.hostile = hostile
	painter.font = font if font != null else preload("res://ui/theme/mandate_fonts.gd").label()
	painter.position = Vector2(cell % COLUMNS, cell / COLUMNS) * CELL
	_root.add_child(painter)
	_render()


func _render() -> void:
	var rows := ceili(float(_root.get_child_count()) / COLUMNS)
	_root.scale = Vector2(pixel_scale, pixel_scale)
	size = Vector2i((Vector2(COLUMNS, rows) * CELL * pixel_scale).ceil())
	render_target_update_mode = SubViewport.UPDATE_ONCE
