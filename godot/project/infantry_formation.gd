class_name InfantryFormation
extends Node3D

## One infantry unit drawn as a block of soldier figures: a company, brigade or
## division stands for hundreds or thousands of soldiers, and the view shows a
## capped number of figures (`figures` in the unit data), each standing for
## soldiers / figures of them. All figures share one mesh in one MultiMesh, so a
## formation is a single draw call whatever its size. As the unit loses hit
## points, figures drop out, scattered through the block rather than from its back
## rank, so a mauled formation visibly thins.
##
## Presentation only. The strength itself, and the firepower that goes with it,
## are native (hit points; see formation_strength_fraction in factions.hpp).

const DEFAULT_FIGURE_HEIGHT_M := 2.0
const MIN_SPACING_M := 1.6
const MAX_SPACING_M := 4.5

# model_path + lod_rank -> {mesh, transform, material}. Every formation of every
# faction shares the figure it loads here.
static var _figure_cache: Dictionary = {}

var _multimesh: MultiMesh
var _view: MultiMeshInstance3D
var _figures := 0
var _soldiers := 0
var _shown_figures := 0


## The soldier mesh in a GLB that stores several levels of detail as separate
## meshes, with the transform that stands it upright, `height` metres tall, with
## its feet on y = 0 and its centre on the origin. lod_rank 0 is the most
## detailed mesh, 1 the next, and so on. Returns {} when the model has no mesh.
static func load_figure(model_path: String, lod_rank: int, height: float, yaw_degrees := 0.0) -> Dictionary:
	var key := "%s|%d|%.3f|%.1f" % [model_path, lod_rank, height, yaw_degrees]
	if _figure_cache.has(key):
		return _figure_cache[key]
	var packed := load(model_path) as PackedScene
	if packed == null:
		return {}
	var root := packed.instantiate()
	var found: Array = []
	_collect_meshes(root, Transform3D.IDENTITY, found)
	root.free()
	if found.is_empty():
		return {}
	# Most detailed first.
	found.sort_custom(func(a, b): return a.triangles > b.triangles)
	var pick: Dictionary = found[clampi(lod_rank, 0, found.size() - 1)]
	var mesh: Mesh = pick.mesh
	var to_root: Transform3D = pick.transform
	var bounds := AABB()
	for endpoint in range(8):
		var point := to_root * mesh.get_aabb().get_endpoint(endpoint)
		bounds = AABB(point, Vector3.ZERO) if endpoint == 0 else bounds.expand(point)
	if bounds.size.y <= 0.0001:
		return {}
	var factor := height / bounds.size.y
	var centre := bounds.get_center()
	var upright := Transform3D(
		Basis(Vector3.UP, deg_to_rad(yaw_degrees)) * Basis.from_scale(Vector3.ONE * factor),
		Basis(Vector3.UP, deg_to_rad(yaw_degrees)) * Vector3(-centre.x * factor, -bounds.position.y * factor, -centre.z * factor))
	var figure := {
		"mesh": mesh,
		"transform": upright * to_root,
		"triangles": pick.triangles,
		"height": height,
	}
	_figure_cache[key] = figure
	return figure


static func _collect_meshes(node: Node, parent_transform: Transform3D, found: Array) -> void:
	var here := parent_transform
	if node is Node3D:
		here = parent_transform * (node as Node3D).transform
	if node is MeshInstance3D and (node as MeshInstance3D).mesh != null:
		var mesh := (node as MeshInstance3D).mesh
		var triangles := 0
		for surface in range(mesh.get_surface_count()):
			triangles += mesh.surface_get_array_index_len(surface) / 3
		found.append({"mesh": mesh, "transform": here, "triangles": triangles})
	for child in node.get_children():
		_collect_meshes(child, here, found)


## Where each of `count` figures stands in a block that fits `radius`: ranks and
## files with a little deterministic scatter, in an order that scatters too (the
## first n entries are what is drawn at n figures).
static func layout(count: int, radius: float) -> PackedVector3Array:
	var columns := maxi(1, int(round(sqrt(float(count) * 1.5))))
	var rows := int(ceil(float(count) / float(columns)))
	var spacing := clampf(radius * 1.7 / float(maxi(columns, rows)), MIN_SPACING_M, MAX_SPACING_M)
	var slots: Array = []
	for index in range(count):
		var column := index % columns
		var row := index / columns
		var jitter_x := (_hash01(index * 2 + 1) - 0.5) * spacing * 0.5
		var jitter_z := (_hash01(index * 2 + 2) - 0.5) * spacing * 0.5
		slots.append({
			"order": _hash01(index * 7 + 3),
			"position": Vector3(
				(float(column) - float(columns - 1) * 0.5) * spacing + jitter_x,
				_hash01(index * 5 + 4) * TAU,
				(float(row) - float(rows - 1) * 0.5) * spacing * 1.15 + jitter_z),
		})
	slots.sort_custom(func(a, b): return a.order < b.order)
	var result := PackedVector3Array()
	for slot in slots:
		# x and z are the ground position; y carries this figure's heading.
		result.append(slot.position)
	return result


static func _hash01(seed_value: int) -> float:
	var value := (seed_value * 2654435761) & 0xFFFFFFFF
	value = ((value >> 13) ^ value) * 1274126177 & 0xFFFFFFFF
	return float(value & 0xFFFF) / 65535.0


## Builds the figures. `figure` comes from load_figure; `radius` is the unit's
## footprint radius.
func configure(figure: Dictionary, figures: int, soldiers: int, radius: float, tint: Color) -> void:
	_figures = maxi(1, figures)
	_soldiers = maxi(_figures, soldiers)
	_multimesh = MultiMesh.new()
	_multimesh.transform_format = MultiMesh.TRANSFORM_3D
	_multimesh.mesh = figure.mesh
	_multimesh.instance_count = _figures
	var slots := layout(_figures, radius)
	var upright: Transform3D = figure.transform
	for index in range(_figures):
		var slot := slots[index]
		var place := Transform3D(Basis(Vector3.UP, slot.y * 0.15), Vector3(slot.x, 0.0, slot.z))
		_multimesh.set_instance_transform(index, place * upright)
	_view = MultiMeshInstance3D.new()
	_view.name = "Figures"
	_view.multimesh = _multimesh
	_view.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_ON
	# The imported material, lightly tinted toward the unit's side.
	var material: Material = (figure.mesh as Mesh).surface_get_material(0)
	if material is StandardMaterial3D:
		var tinted := (material as StandardMaterial3D).duplicate() as StandardMaterial3D
		tinted.albedo_color = Color.WHITE.lerp(tint, 0.3)
		tinted.cull_mode = BaseMaterial3D.CULL_DISABLED
		_view.material_override = tinted
	add_child(_view)
	_shown_figures = _figures
	_multimesh.visible_instance_count = _figures


## Draws the figures that the remaining strength (0 to 1) keeps alive. The last
## figure stays while any strength remains.
func set_strength(fraction: float) -> void:
	if _multimesh == null:
		return
	var alive := 0 if fraction <= 0.0 else clampi(int(ceil(fraction * float(_figures))), 1, _figures)
	if alive != _shown_figures:
		_shown_figures = alive
		_multimesh.visible_instance_count = alive


func shown_figures() -> int:
	return _shown_figures


func figure_count() -> int:
	return _figures


## Soldiers still standing in the formation, for the unit's panel and tooltip.
func soldiers_remaining(fraction: float) -> int:
	return int(round(clampf(fraction, 0.0, 1.0) * float(_soldiers)))


## Each figure stands for this many soldiers at full strength.
func soldiers_per_figure() -> float:
	return float(_soldiers) / float(maxi(1, _figures))
