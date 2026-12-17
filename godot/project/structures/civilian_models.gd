extends RefCounted
## Simple village buildings for the types that have no imported model: walls, a pitched or flat
## roof, doors and windows, in one vertex-coloured mesh. Built at the size the simulation was told,
## standing on y = 0 and centred, with the long side along x and the front toward +z.

const GLASS := Color("#2c3a44")
const DOOR := Color("#4a3a2c")
const TRIM := Color("#c9c4b6")
const STYLES := {
	"house": {"walls": Color("#cfc3ab"), "roof": Color("#8a4b3c"), "pitch": 0.45, "bays": 3, "floors": 1, "door": Vector2(2.2, 3.4)},
	"shed": {"walls": Color("#7d6a52"), "roof": Color("#5b5f60"), "pitch": 0.3, "bays": 2, "floors": 1, "door": Vector2(6.0, 4.6)},
	"utility": {"walls": Color("#b3aea2"), "roof": Color("#5d6466"), "pitch": 0.0, "bays": 4, "floors": 2, "door": Vector2(4.0, 4.0)},
	"warehouse": {"walls": Color("#8f9a96"), "roof": Color("#7b4f3b"), "pitch": 0.3, "bays": 6, "floors": 1, "door": Vector2(10.0, 8.0)},
}


static func has_style(id: String) -> bool:
	return STYLES.has(id)


static func build(id: String, size: Vector3) -> ArrayMesh:
	var style: Dictionary = STYLES[id]
	var tool := SurfaceTool.new()
	tool.begin(Mesh.PRIMITIVE_TRIANGLES)
	var half := Vector3(size.x * 0.5, 0.0, size.z * 0.5)
	var pitch := float(style.pitch)
	var eaves := size.y * (1.0 - pitch) if pitch > 0.0 else size.y - 1.0
	var walls: Color = style.walls
	var roof: Color = style.roof

	# Walls, then the roof.
	_box(tool, Vector3(0.0, eaves * 0.5, 0.0), Vector3(size.x, eaves, size.z), walls)
	if pitch > 0.0:
		var ridge_left := Vector3(-half.x, size.y, 0.0)
		var ridge_right := Vector3(half.x, size.y, 0.0)
		for side in [1.0, -1.0]:
			var left := Vector3(-half.x - 0.6, eaves - 0.2, side * (half.z + 0.8))
			var right := Vector3(half.x + 0.6, eaves - 0.2, side * (half.z + 0.8))
			_quad(tool, left, right, ridge_right, ridge_left, roof, Vector3(0.0, half.z, side * (size.y - eaves)).normalized())
		for side in [1.0, -1.0]:
			_triangle(tool, Vector3(side * half.x, eaves, -half.z), Vector3(side * half.x, eaves, half.z),
				Vector3(side * half.x, size.y, 0.0), walls, Vector3(side, 0.0, 0.0))
	else:
		_box(tool, Vector3(0.0, eaves + 0.5, 0.0), Vector3(size.x + 1.0, 1.0, size.z + 1.0), roof)
		_box(tool, Vector3(size.x * 0.2, size.y + 0.8, 0.0), Vector3(size.x * 0.18, 1.6, size.z * 0.3), TRIM)

	# A door in the middle of the front, windows front and back.
	var door: Vector2 = style.door
	var door_height := minf(door.y, eaves * 0.8)
	_face_panel(tool, 0.0, door_height * 0.5, Vector2(door.x, door_height), half.z, 1.0, DOOR)
	var bays := int(style.bays)
	var floors := int(style.floors)
	var bay := size.x / float(bays)
	var storey := eaves / float(floors)
	for floor_index in floors:
		for index in bays:
			var x := -half.x + bay * (float(index) + 0.5)
			var y := storey * (float(floor_index) + 0.58)
			var pane := Vector2(minf(bay * 0.42, 4.0), minf(storey * 0.32, 3.0))
			for side in [1.0, -1.0]:
				if side > 0.0 and floor_index == 0 and absf(x) < door.x * 0.5 + pane.x * 0.5:
					continue
				_face_panel(tool, x, y, pane, half.z, side, GLASS)

	var material := StandardMaterial3D.new()
	material.vertex_color_use_as_albedo = true
	material.roughness = 0.9
	tool.set_material(material)
	return tool.commit()


static func _face_panel(tool: SurfaceTool, x: float, y: float, size: Vector2, depth: float, side: float, color: Color) -> void:
	var z := side * (depth + 0.08)
	var half := size * 0.5
	_quad(tool, Vector3(x - half.x, y - half.y, z), Vector3(x + half.x, y - half.y, z),
		Vector3(x + half.x, y + half.y, z), Vector3(x - half.x, y + half.y, z), color, Vector3(0.0, 0.0, side))


static func _box(tool: SurfaceTool, center: Vector3, size: Vector3, color: Color) -> void:
	var h := size * 0.5
	for axis in [Vector3.RIGHT, Vector3.LEFT, Vector3.UP, Vector3.DOWN, Vector3.BACK, Vector3.FORWARD]:
		var up := Vector3.UP if absf(axis.y) < 0.5 else Vector3.BACK
		var across: Vector3 = up.cross(axis)
		var corners: Array[Vector3] = []
		for offset: Vector2 in [Vector2(-1, -1), Vector2(1, -1), Vector2(1, 1), Vector2(-1, 1)]:
			corners.append(center + (axis + across * offset.x + up * offset.y) * h)
		_quad(tool, corners[0], corners[1], corners[2], corners[3], color, axis)


static func _quad(tool: SurfaceTool, a: Vector3, b: Vector3, c: Vector3, d: Vector3, color: Color, normal: Vector3) -> void:
	_triangle(tool, a, b, c, color, normal)
	_triangle(tool, a, c, d, color, normal)


static func _triangle(tool: SurfaceTool, a: Vector3, b: Vector3, c: Vector3, color: Color, normal: Vector3) -> void:
	# Godot's front face is the one wound clockwise as seen from where the normal points.
	var points := [a, b, c] if (b - a).cross(c - a).dot(normal) < 0.0 else [a, c, b]
	for point: Vector3 in points:
		tool.set_color(color)
		tool.set_normal(normal)
		tool.add_vertex(point)
