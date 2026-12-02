extends RefCounted
## The looks of the Materials sites and fuel depots (res://visuals/site_models.json).
## Presentation only: which look a site has never reaches the simulation.

const PATH := "res://visuals/site_models.json"

static var _data: Dictionary = {}
static var _scenes: Dictionary = {}
static var _barrel_mesh: Mesh = null


static func data() -> Dictionary:
	if _data.is_empty():
		var parsed: Variant = JSON.parse_string(FileAccess.get_file_as_string(PATH))
		_data = parsed if parsed is Dictionary else {"looks": {}, "fallback": {}}
	return _data


static func looks() -> Dictionary:
	return data().get("looks", {})


## The site's own look when it names a known one; otherwise fallback[kind][id mod count],
## so a site without a look always gets the same one.
static func look_for(site_id: int, kind: String, named: String = "") -> String:
	if not named.is_empty() and looks().has(named):
		return named
	var order: Array = data().get("fallback", {}).get(kind, [])
	if order.is_empty():
		order = looks().keys()
		order.sort()
	return String(order[posmod(site_id, order.size())]) if not order.is_empty() else ""


static func kind_of_depot(depot_kind: String) -> String:
	return "fuel_military" if depot_kind == "military" else "fuel_civilian"


static func scene(path: String) -> PackedScene:
	if not _scenes.has(path):
		_scenes[path] = load(path) as PackedScene
	return _scenes[path]


static func size_of(look: String) -> Vector3:
	var size: Array = looks().get(look, {}).get("size_m", [20.0, 15.0, 20.0])
	return Vector3(float(size[0]), float(size[1]), float(size[2]))


## Barrel positions in the site frame, from the look's barrel rows.
static func barrel_positions(look: String) -> Array[Vector3]:
	var positions: Array[Vector3] = []
	var rows: Dictionary = looks().get(look, {}).get("barrels", {})
	if rows.is_empty():
		return positions
	var step := float(rows.get("z_step", 1.0))
	var z_from := float(rows.get("z_from", 0.0))
	var count := int(floor((float(rows.get("z_to", 0.0)) - z_from) / step + 0.001)) + 1
	for x in rows.get("columns_x", []):
		for i in range(count):
			positions.append(Vector3(float(x), 0.0, z_from + step * i))
	return positions


static func _first_mesh(node: Node) -> Mesh:
	if node is MeshInstance3D and (node as MeshInstance3D).mesh != null:
		return (node as MeshInstance3D).mesh
	for child in node.get_children():
		var found := _first_mesh(child)
		if found != null:
			return found
	return null


static func barrel_mesh() -> Mesh:
	if _barrel_mesh == null:
		var packed := scene(String(data().get("barrel", {}).get("scene", "")))
		if packed != null:
			var sample := packed.instantiate()
			_barrel_mesh = _first_mesh(sample)
			sample.free()
	return _barrel_mesh


## The look's structure, its semi tankers (instances) and its barrels (one MultiMesh), in the site frame.
static func build(look: String) -> Node3D:
	var root := Node3D.new()
	root.name = "SiteModel"
	var definition: Dictionary = looks().get(look, {})
	var structure := scene(String(definition.get("scene", "")))
	if structure != null:
		var model := structure.instantiate() as Node3D
		model.name = "Structure"
		root.add_child(model)
	var truck := scene(String(data().get("truck", {}).get("scene", "")))
	for i in range(definition.get("trucks", []).size()):
		var slot: Dictionary = definition.trucks[i]
		if truck == null:
			break
		var tanker := truck.instantiate() as Node3D
		tanker.name = "Tanker_%d" % i
		var at: Array = slot.get("position", [0, 0])
		tanker.position = Vector3(float(at[0]), 0.0, float(at[1]))
		tanker.rotation.y = deg_to_rad(float(slot.get("yaw_degrees", 0.0)))
		root.add_child(tanker)
	var positions := barrel_positions(look)
	var mesh := barrel_mesh()
	if not positions.is_empty() and mesh != null:
		var multimesh := MultiMesh.new()
		multimesh.transform_format = MultiMesh.TRANSFORM_3D
		multimesh.mesh = mesh
		multimesh.instance_count = positions.size()
		for i in range(positions.size()):
			multimesh.set_instance_transform(i, Transform3D(Basis(Vector3.UP, float(i % 7) * 0.9), positions[i]))
		var barrels := MultiMeshInstance3D.new()
		barrels.name = "Barrels"
		barrels.multimesh = multimesh
		root.add_child(barrels)
	return root
