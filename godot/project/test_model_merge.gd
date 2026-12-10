extends SceneTree
## tools/merge_parts_import.gd: every multi-part unit model is merged at import,
## with the same triangles in the same place as its source file.

const MergeScript = preload("res://tools/merge_parts_import.gd")
# Infantry formations and trees have their own mesh loaders.
const OWN_LOADERS := ["infantry_rts_soldier.glb", "oak_tree_user_1.glb"]

var checks := 0
var failures := 0


func check(passed: bool, message: String) -> void:
	checks += 1
	if not passed:
		failures += 1
		printerr("FAIL: ", message)


func _init() -> void:
	call_deferred("_run")


func _run() -> void:
	_synthetic()
	var parsed = JSON.parse_string(FileAccess.get_file_as_string(MergeScript.DEFINITIONS))
	var seen := {}
	var merged_models := 0
	for definition in parsed.visual_definitions:
		var path := String(definition.model_path)
		if seen.has(path) or path.get_file() in OWN_LOADERS or not ResourceLoader.exists(path):
			continue
		seen[path] = true
		var document := GLTFDocument.new()
		var state := GLTFState.new()
		if document.append_from_file(path, state) != OK:
			check(false, "%s: source file does not parse" % path)
			continue
		var source := document.generate_scene(state) as Node3D
		var animated := not source.find_children("*", "AnimationPlayer", true, false).is_empty()
		var wanted := _stats(source, definition)
		var imported := (load(path) as PackedScene).instantiate() as Node3D
		if animated:
			check(not imported.has_meta("mow_merged"), "%s: an animated model stays unmerged" % path.get_file())
		elif int(wanted.parts) > 1:
			merged_models += 1
			_compare(path.get_file(), imported, definition, wanted)
		source.free()
		imported.free()
	check(merged_models >= 25, "at least 25 multi-part models are merged (%d)" % merged_models)
	print("MODEL_MERGE checks=%d failures=%d" % [checks, failures])
	quit(1 if failures > 0 else 0)


func _compare(file: String, imported: Node3D, definition: Dictionary, wanted: Dictionary) -> void:
	if not imported.has_meta("mow_merged"):
		check(false, "%s: %d parts and no merge (set import_script/path in its .import)" % [file, wanted.parts])
		return
	check(imported.get_meta("mow_merged") == MergeScript.signature(definition), "%s: reimport it, its visual definition changed" % file)
	# The cut already happened at import, so count everything.
	var got := _stats(imported, {})
	check(int(got.triangles) == int(wanted.triangles), "%s: keeps its %d triangles (%d)" % [file, wanted.triangles, got.triangles])
	var bounds: AABB = got.bounds
	var source_bounds: AABB = wanted.bounds
	var slack := source_bounds.size.length() * 0.002
	check(bounds.position.distance_to(source_bounds.position) <= slack and bounds.end.distance_to(source_bounds.end) <= slack,
		"%s: stays where it was (%s, source %s)" % [file, bounds, source_bounds])
	check(int(got.parts) <= int(got.tags), "%s: one mesh per LOD tag (%d meshes)" % [file, got.parts])
	for node in imported.find_children("*", "MeshInstance3D", true, false):
		var mesh := (node as MeshInstance3D).mesh as ArrayMesh
		check(mesh.shadow_mesh != null and mesh.shadow_mesh.get_surface_count() == mesh.get_surface_count(), "%s: has a shadow mesh" % file)


# Mesh count, triangles and bounds in the model root's space, after the cut the
# definition asks for.
func _stats(scene: Node3D, definition: Dictionary) -> Dictionary:
	var parts := 0
	var triangles := 0
	var bounds = null
	var tags := {}
	for node in scene.find_children("*", "", true, false):
		var mesh: Mesh = null
		if node is MeshInstance3D:
			mesh = (node as MeshInstance3D).mesh
		elif node is ImporterMeshInstance3D:
			mesh = (node as ImporterMeshInstance3D).mesh.get_mesh()
		if mesh == null:
			continue
		var to_scene := Transform3D.IDENTITY
		var current: Node = node
		while current != scene:
			to_scene = (current as Node3D).transform * to_scene
			current = current.get_parent()
		parts += 1
		var at := String(node.name).rfind("_LOD")
		tags[String(node.name).substr(at) if at >= 0 else ""] = true
		for surface in range(mesh.get_surface_count()):
			var arrays := mesh.surface_get_arrays(surface)
			var vertices: PackedVector3Array = arrays[Mesh.ARRAY_VERTEX]
			var box := AABB(to_scene * vertices[0], Vector3.ZERO)
			for vertex in vertices:
				box = box.expand(to_scene * vertex)
			if definition.has("isolate"):
				var spec: Dictionary = definition.isolate
				var offset := Vector2(box.get_center().x - float(spec.center[0]), box.get_center().z - float(spec.center[1]))
				if absf(offset.x) > float(spec.half_extent[0]) or absf(offset.y) > float(spec.half_extent[1]):
					continue
			bounds = box if bounds == null else (bounds as AABB).merge(box)
			var count: int = (arrays[Mesh.ARRAY_INDEX] as PackedInt32Array).size() if arrays[Mesh.ARRAY_INDEX] != null else vertices.size()
			triangles += count / 3
	return {"parts": parts, "triangles": triangles, "bounds": bounds if bounds != null else AABB(), "tags": tags.size()}


# Two LOD levels of a plain part and a mirrored one, with look-alike materials.
func _synthetic() -> void:
	var scene := Node3D.new()
	for tag in ["_LOD0", "_LOD1"]:
		for mirrored in [false, true]:
			var part := MeshInstance3D.new()
			part.name = "Hull%s%s" % ["B" if mirrored else "A", tag]
			var box := BoxMesh.new()
			var mesh := ArrayMesh.new()
			mesh.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, box.get_mesh_arrays())
			mesh.surface_set_material(0, StandardMaterial3D.new())
			part.mesh = mesh
			part.position.x = 3.0 if mirrored else -3.0
			if mirrored:
				part.scale.x = -1.0
			scene.add_child(part)
	MergeScript.merge(scene, {})
	var names: Array = scene.get_children().map(func(child: Node): return String(child.name))
	check(names == ["Merged_LOD0", "Merged_LOD1"], "one mesh per LOD level, tag kept (%s)" % [names])
	for child in scene.get_children():
		var mesh := (child as MeshInstance3D).mesh
		check(mesh.get_surface_count() == 1, "look-alike materials share one surface")
		var arrays := mesh.surface_get_arrays(0)
		var vertices: PackedVector3Array = arrays[Mesh.ARRAY_VERTEX]
		var normals: PackedVector3Array = arrays[Mesh.ARRAY_NORMAL]
		var indices: PackedInt32Array = arrays[Mesh.ARRAY_INDEX]
		var against := 0
		for start in range(0, indices.size(), 3):
			var a := indices[start]
			var b := indices[start + 1]
			var c := indices[start + 2]
			if (vertices[c] - vertices[a]).cross(vertices[b] - vertices[a]).dot(normals[a] + normals[b] + normals[c]) <= 0.0:
				against += 1
		check(indices.size() == 72 and against == 0, "both boxes wind with their normals (%d triangles do not)" % against)
	scene.free()
