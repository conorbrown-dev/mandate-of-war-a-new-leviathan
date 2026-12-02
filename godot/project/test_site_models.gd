extends SceneTree
## The looks of the Materials sites and fuel depots (res://visuals/site_models.json):
## - every look's structure, the semi tanker and the barrel load, and keep to their triangle budgets
##   (structures 20k, the tanker 4k, the barrel 300);
## - a built site, trucks and barrels included, is at most 60 m across and 15-45 m tall (the ammunition
##   bunkers are low earth-covered magazines, so they are held to at most 45 m only);
## - the truck slots are trucks and the barrels are one MultiMesh;
## - every site in main.gd MATERIAL_SITES and scenarios/fuel_depots.json names a known look;
## - a site without a look falls back by id, the same way every time.

const SiteModels := preload("res://site_models.gd")
const MainScript := preload("res://main.gd")
const LOW_LOOKS := ["ammo_bunkers"]

var checks := 0
var failures := 0


func check(condition: bool, reason: String) -> void:
	checks += 1
	if not condition:
		failures += 1
		push_error("SITE_MODELS FAIL: " + reason)


func _triangles(node: Node) -> int:
	var count := 0
	if node is MeshInstance3D and (node as MeshInstance3D).mesh != null:
		var mesh: Mesh = (node as MeshInstance3D).mesh
		for surface in range(mesh.get_surface_count()):
			var arrays := mesh.surface_get_arrays(surface)
			var indices: PackedInt32Array = arrays[Mesh.ARRAY_INDEX] if arrays[Mesh.ARRAY_INDEX] != null else PackedInt32Array()
			count += indices.size() / 3 if indices.size() > 0 else (arrays[Mesh.ARRAY_VERTEX] as PackedVector3Array).size() / 3
	for child in node.get_children():
		count += _triangles(child)
	return count


func _bounds(node: Node, parent: Transform3D, box: Array) -> void:
	var here := parent
	if node is Node3D:
		here = parent * (node as Node3D).transform
	var local := AABB()
	var has_box := false
	if node is MeshInstance3D and (node as MeshInstance3D).mesh != null:
		local = (node as MeshInstance3D).mesh.get_aabb()
		has_box = true
	elif node is MultiMeshInstance3D and (node as MultiMeshInstance3D).multimesh != null:
		local = (node as MultiMeshInstance3D).multimesh.get_aabb()
		has_box = true
	if has_box:
		var world := here * local
		box[0] = world if box[0] == null else (box[0] as AABB).merge(world)
	for child in node.get_children():
		_bounds(child, here, box)


func _initialize() -> void:
	var data := SiteModels.data()
	var looks := SiteModels.looks()
	check(looks.size() == 7, "seven looks (%d)" % looks.size())
	for name in ["steel_mill", "chip_fab", "tire_factory", "ammo_bunkers", "refinery", "tank_farm", "fuel_yard"]:
		check(looks.has(name), "the %s look exists" % name)

	# The parts on their own, against their budgets.
	for part in [["truck", 4000], ["barrel", 300]]:
		var entry: Dictionary = data.get(part[0], {})
		var packed := SiteModels.scene(String(entry.get("scene", "")))
		check(packed != null, "the %s loads" % part[0])
		if packed != null:
			var sample := packed.instantiate()
			var triangles := _triangles(sample)
			check(triangles > 0 and triangles <= int(part[1]), "the %s keeps to %d triangles (%d)" % [part[0], part[1], triangles])
			sample.free()
	check(SiteModels.barrel_mesh() != null, "the barrel has a mesh for the MultiMesh")

	for look: String in looks:
		var definition: Dictionary = looks[look]
		var packed := SiteModels.scene(String(definition.get("scene", "")))
		check(packed != null, "%s loads" % look)
		if packed == null:
			continue
		var structure := packed.instantiate()
		var triangles := _triangles(structure)
		check(triangles > 0 and triangles <= 20000, "%s keeps to 20k triangles (%d)" % [look, triangles])
		check(triangles <= int(definition.get("triangle_budget", 0)), "%s is within its own budget" % look)
		structure.free()
		var site := SiteModels.build(look)
		var box: Array = [null]
		_bounds(site, Transform3D.IDENTITY, box)
		var size: Vector3 = (box[0] as AABB).size if box[0] != null else Vector3.ZERO
		var across := maxf(size.x, size.z)
		check(across > 10.0 and across <= 60.0, "%s is at most 60 m across (%.1f)" % [look, across])
		check(size.y <= 45.0 and (size.y >= 15.0 or LOW_LOOKS.has(look)), "%s is 15-45 m tall (%.1f)" % [look, size.y])
		check(absf((box[0] as AABB).position.y) < 0.05, "%s stands on the ground (lowest point %.2f m)" % [look, (box[0] as AABB).position.y])
		var trucks := 0
		var barrels := 0
		for child in site.get_children():
			if String(child.name).begins_with("Tanker_"):
				trucks += 1
			if child is MultiMeshInstance3D:
				barrels += (child as MultiMeshInstance3D).multimesh.instance_count
		check(trucks == definition.get("trucks", []).size(), "%s has a truck in each slot (%d)" % [look, trucks])
		check(barrels == SiteModels.barrel_positions(look).size(), "%s draws its barrels as one MultiMesh (%d)" % [look, barrels])
		site.free()
	check(SiteModels.barrel_positions("fuel_yard").size() >= 24, "the fuel yard has rows of barrels")
	check(looks.tank_farm.trucks.size() == 2, "the tank farm has two semi tankers")
	check(looks.fuel_yard.trucks.size() >= 2 and looks.fuel_yard.trucks.size() <= 3, "the fuel yard has two or three semi tankers")

	# Every site names a known look.
	var expected := {900: "steel_mill", 901: "chip_fab", 902: "tire_factory", 903: "ammo_bunkers",
		910: "refinery", 912: "refinery", 911: "tank_farm", 913: "tank_farm", 920: "fuel_yard", 921: "fuel_yard"}
	for site: Dictionary in MainScript.MATERIAL_SITES:
		var named := String(site.get("look", ""))
		check(looks.has(named), "Materials site %d names a known look (%s)" % [int(site.id), named])
		check(SiteModels.look_for(int(site.id), "material", named) == expected.get(int(site.id), ""), "Materials site %d is %s" % [int(site.id), expected.get(int(site.id), "?")])
	var depots: Dictionary = JSON.parse_string(FileAccess.get_file_as_string("res://scenarios/fuel_depots.json"))
	for depot: Dictionary in depots.depots:
		var named := String(depot.get("look", ""))
		check(looks.has(named), "fuel depot %d names a known look (%s)" % [int(depot.id), named])
		var look := SiteModels.look_for(int(depot.id), SiteModels.kind_of_depot(String(depot.kind)), named)
		check(look == expected.get(int(depot.id), ""), "fuel depot %d is %s (%s)" % [int(depot.id), expected.get(int(depot.id), "?"), look])

	# Fallback: by id, stable, always a known look of the right kind.
	for kind in ["material", "fuel_civilian", "fuel_military"]:
		var order: Array = data.fallback[kind]
		for id in range(-3, 40):
			var first := SiteModels.look_for(id, kind)
			check(looks.has(first) and first == SiteModels.look_for(id, kind), "a %s site %d falls back to a known look" % [kind, id])
			check(first == String(order[posmod(id, order.size())]), "a %s site %d falls back by id" % [kind, id])
			check(SiteModels.look_for(id, kind, "no_such_look") == first, "an unknown look falls back the same way")

	print("SITE_MODELS checks=%d failures=%d" % [checks, failures])
	quit(1 if failures > 0 else 0)
