extends Node3D
## Earthmovers on a structure site while its earthworks run: a bulldozer pushing back and forth,
## an excavator digging and, on a large site, a second bulldozer, on a pad of bare earth inside the
## cell footprint. They leave when the job finishes. Presentation only: what it shows comes from the
## bridge's get_active_earthworks, and nothing here reaches the simulation.

const MODELS_PATH := "res://visuals/earthmovers.json"
## A site this many metres across or more gets a second bulldozer.
const LARGE_SITE_M := 150.0

var _scenes := {}            # kind -> PackedScene
var _sites := {}             # key -> {root, machines: Array, job}
var _time := 0.0
var _pad_material: StandardMaterial3D


func _ready() -> void:
	var parsed: Variant = JSON.parse_string(FileAccess.get_file_as_string(MODELS_PATH))
	if parsed is Dictionary:
		for model: Dictionary in parsed.get("models", []):
			var scene := load(String(model.get("scene", ""))) as PackedScene
			if scene != null:
				_scenes[String(model.get("kind", ""))] = scene
	_pad_material = StandardMaterial3D.new()
	_pad_material.albedo_color = Color("#6b5135")
	_pad_material.roughness = 1.0


static func key_of(job: Dictionary) -> String:
	return "%d:%d" % [roundi(float(job.x) * 8.0), roundi(float(job.y) * 8.0)]


## The sites being levelled now. `height_at` gives the ground's height; `shown` says whether the
## player may see a job (its own side's, or one in sight).
func sync(jobs: Array, height_at: Callable, shown: Callable) -> void:
	var live := {}
	for job: Dictionary in jobs:
		if not bool(shown.call(job)):
			continue
		var key := key_of(job)
		live[key] = true
		if not _sites.has(key):
			_sites[key] = _make_site(job, height_at)
		_sites[key].job = job
	for key in _sites.keys():
		if not live.has(key):
			(_sites[key].root as Node3D).queue_free()
			_sites.erase(key)


func site_count() -> int:
	return _sites.size()


func machine_count() -> int:
	var count := 0
	for site: Dictionary in _sites.values():
		count += (site.machines as Array).size()
	return count


func _make_site(job: Dictionary, height_at: Callable) -> Dictionary:
	var root := Node3D.new()
	root.name = "Earthworks_%s" % key_of(job).replace(":", "_").replace("-", "m")
	var x := float(job.x)
	var z := float(job.y)
	var half_x := float(job.half_x)
	var half_z := float(job.half_y)
	root.position = Vector3(x, float(height_at.call(x, z)), z)
	add_child(root)
	var pad := MeshInstance3D.new()
	pad.name = "BareEarth"
	var plane := PlaneMesh.new()
	plane.size = Vector2(half_x * 2.0, half_z * 2.0)
	pad.mesh = plane
	pad.material_override = _pad_material
	pad.position = Vector3(0.0, 0.35, 0.0)
	root.add_child(pad)
	var machines: Array = []
	var kinds := ["bulldozer", "excavator"]
	if maxf(half_x, half_z) * 2.0 >= LARGE_SITE_M:
		kinds.append("bulldozer")
	for index in range(kinds.size()):
		var scene: PackedScene = _scenes.get(kinds[index], null)
		var machine: Node3D = scene.instantiate() as Node3D if scene != null else _primitive_machine(kinds[index])
		machine.name = "%s_%d" % [String(kinds[index]).capitalize(), index]
		root.add_child(machine)
		machines.append({"node": machine, "kind": kinds[index], "lane": (float(index) - float(kinds.size() - 1) * 0.5)})
	var site := {"root": root, "machines": machines, "job": job, "half_x": half_x, "half_z": half_z, "height_at": height_at}
	_place_machines(site)
	return site


func _primitive_machine(kind: String) -> Node3D:
	var body := MeshInstance3D.new()
	var box := BoxMesh.new()
	box.size = Vector3(3.5, 2.5, 6.0) if kind == "bulldozer" else Vector3(3.0, 3.0, 5.0)
	body.mesh = box
	var material := StandardMaterial3D.new()
	material.albedo_color = Color("#d9a520")
	body.material_override = material
	var holder := Node3D.new()
	body.position.y = box.size.y * 0.5
	holder.add_child(body)
	return holder


func _process(delta: float) -> void:
	_time += delta
	for site: Dictionary in _sites.values():
		_place_machines(site)


# Bulldozers push along the site's length and back; the excavator turns as it digs. Each keeps to
# its own lane inside the footprint.
func _place_machines(site: Dictionary) -> void:
	var half_x: float = site.half_x
	var half_z: float = site.half_z
	for machine: Dictionary in site.machines:
		var node: Node3D = machine.node
		var lane: float = machine.lane
		var across := clampf(lane * half_x * 0.6, -half_x * 0.7, half_x * 0.7)
		if String(machine.kind) == "bulldozer":
			var reach := maxf(half_z - 5.0, 1.0)
			var phase := _time * 0.35 + lane * 1.7
			node.position = Vector3(across, 0.0, sin(phase) * reach)
			node.rotation.y = 0.0 if cos(phase) < 0.0 else PI
		else:
			node.position = Vector3(across, 0.0, -half_z * 0.3)
			node.rotation.y = sin(_time * 0.6) * 0.9
		# On the ground under it, which the earthworks have not levelled yet.
		var root: Node3D = site.root
		var ground := float((site.height_at as Callable).call(root.position.x + node.position.x, root.position.z + node.position.z))
		node.position.y = ground - root.position.y + 0.1
