@tool
extends EditorScenePostImport
## Import step for unit models: parts that share a material become one surface,
## so a unit costs one draw call per material instead of one per part. A model
## opts in with import_script/path in its .import file.
##
## It runs at import so the merged mesh gets its own LODs and shadow mesh. The
## fixes the visual definition asks for (the "isolate" cut, the winding repair,
## the opaque materials) happen here first, and UnitVisualRoot skips them for a
## merged model. Godot does not reimport when visual_definitions.json changes:
## after editing one of those fields, reimport the model (test_model_merge.gd
## fails until you do).
##
## Parts are merged per LOD tag ("..._LOD1"), keeping the tag. Models with
## animations, skins or blend shapes are left alone.

const UnitVisualRootScript = preload("res://unit_visual_root.gd")
const DEFINITIONS := "res://visuals/visual_definitions.json"


func _post_import(scene: Node) -> Object:
	merge(scene as Node3D, definition_for(get_source_file()))
	return scene


static func definition_for(model_path: String) -> Dictionary:
	var parsed = JSON.parse_string(FileAccess.get_file_as_string(DEFINITIONS))
	for definition in parsed.visual_definitions:
		if String(definition.model_path) == model_path:
			return definition
	return {}


## The definition fields baked into a merged model.
static func signature(definition: Dictionary) -> String:
	var isolate: Dictionary = definition.get("isolate", {})
	return JSON.stringify([isolate.get("center"), isolate.get("half_extent"),
		bool(definition.get("repair_winding", false)), definition.get("opaque_materials", [])])


static func merge(scene: Node3D, definition: Dictionary) -> void:
	if scene == null or not scene.find_children("*", "AnimationPlayer", true, false).is_empty():
		return
	var parts: Array[MeshInstance3D] = []
	for node in scene.find_children("*", "MeshInstance3D", true, false):
		var part := node as MeshInstance3D
		if part.mesh == null:
			continue
		if part.skin != null or (part.mesh is ArrayMesh and (part.mesh as ArrayMesh).get_blend_shape_count() > 0):
			return
		for surface in range(part.mesh.get_surface_count()):
			if (part.mesh as ArrayMesh).surface_get_primitive_type(surface) != Mesh.PRIMITIVE_TRIANGLES:
				return
		parts.append(part)

	var area = null
	if definition.has("isolate"):
		var spec: Dictionary = definition.isolate
		var half := Vector2(float(spec.half_extent[0]), float(spec.half_extent[1]))
		area = Rect2(Vector2(float(spec.center[0]), float(spec.center[1])) - half, half * 2.0)
	var repair := bool(definition.get("repair_winding", false))
	var opaque_names: Array = definition.get("opaque_materials", [])
	var opaque_copies := {}

	# LOD tag -> merge key -> {material, arrays}
	var groups := {}
	for part in parts:
		var tag := ""
		var at := String(part.name).rfind("_LOD")
		if at >= 0:
			tag = String(part.name).substr(at)
		var to_scene := Transform3D.IDENTITY
		var shown := true
		var current: Node = part
		while current != scene:
			to_scene = (current as Node3D).transform * to_scene
			shown = shown and (current as Node3D).visible
			current = current.get_parent()
		if not shown:
			continue
		var mesh: Mesh = part.mesh
		if repair:
			var mirrored := part.transform.basis.determinant() < 0.0
			mesh = UnitVisualRootScript.repaired_winding(mesh, mirrored)
			if mirrored:
				# The mesh now carries the mirror, so the transform no longer does.
				to_scene = to_scene * Transform3D(Basis.from_scale(Vector3(1, 1, -1)), Vector3.ZERO)
		for surface in range(mesh.get_surface_count()):
			var arrays := mesh.surface_get_arrays(surface)
			var vertices: PackedVector3Array = arrays[Mesh.ARRAY_VERTEX]
			if vertices.is_empty():
				continue
			if area != null:
				var box := AABB(to_scene * vertices[0], Vector3.ZERO)
				for vertex in vertices:
					box = box.expand(to_scene * vertex)
				if not (area as Rect2).has_point(Vector2(box.get_center().x, box.get_center().z)):
					continue
			var material: Material = part.material_override
			if material == null:
				material = part.get_surface_override_material(surface)
			if material == null:
				material = part.mesh.surface_get_material(surface)
			if material is BaseMaterial3D and opaque_names.has(material.resource_name):
				if not opaque_copies.has(material):
					var opaque := material.duplicate() as BaseMaterial3D
					opaque.transparency = BaseMaterial3D.TRANSPARENCY_DISABLED
					opaque.albedo_color.a = 1.0
					opaque_copies[material] = opaque
				material = opaque_copies[material]
			_transform_arrays(arrays, to_scene)
			# Surfaces only join if they carry the same vertex channels.
			var channels := []
			for channel in range(Mesh.ARRAY_MAX):
				if channel != Mesh.ARRAY_INDEX and arrays[channel] != null:
					channels.append(channel)
			# Custom vertex channels keep the format their data was written in.
			var custom_bits: int = (1 << (Mesh.ARRAY_FORMAT_CUSTOM_BITS * 4)) - 1
			var flags: int = (mesh as ArrayMesh).surface_get_format(surface) & (custom_bits << Mesh.ARRAY_FORMAT_CUSTOM_BASE)
			var key := "%s|%s|%d" % [_material_key(material), channels, flags]
			if not groups.has(tag):
				groups[tag] = {}
			if not groups[tag].has(key):
				groups[tag][key] = {"material": material, "arrays": arrays, "flags": flags}
			else:
				_append(groups[tag][key].arrays, arrays)

	if groups.is_empty():
		return
	for part in parts:
		part.mesh = null
	_prune(scene)
	for tag in groups:
		var merged := MeshInstance3D.new()
		merged.name = "Merged" + tag
		merged.mesh = _build_mesh(groups[tag].values())
		scene.add_child(merged)
		merged.owner = scene
	scene.set_meta("mow_merged", signature(definition))


# Frees the emptied part nodes and the plain nodes that only held them.
static func _prune(node: Node) -> void:
	for child in node.get_children():
		_prune(child)
		var empty_part: bool = child is MeshInstance3D and (child as MeshInstance3D).mesh == null
		if (empty_part or child.get_class() == "Node3D") and child.get_child_count() == 0:
			node.remove_child(child)
			child.free()


# Moves a surface into the model root's space, with whole triangles.
static func _transform_arrays(arrays: Array, to_scene: Transform3D) -> void:
	var vertices: PackedVector3Array = arrays[Mesh.ARRAY_VERTEX]
	var count := vertices.size()
	var indices: PackedInt32Array = arrays[Mesh.ARRAY_INDEX] if arrays[Mesh.ARRAY_INDEX] != null else PackedInt32Array(range(count))
	var mirrored := to_scene.basis.determinant() < 0.0
	for index in range(count):
		vertices[index] = to_scene * vertices[index]
	arrays[Mesh.ARRAY_VERTEX] = vertices
	if arrays[Mesh.ARRAY_NORMAL] != null:
		var normals: PackedVector3Array = arrays[Mesh.ARRAY_NORMAL]
		var normal_basis := to_scene.basis.inverse().transposed()
		for index in range(normals.size()):
			normals[index] = (normal_basis * normals[index]).normalized()
		arrays[Mesh.ARRAY_NORMAL] = normals
	if arrays[Mesh.ARRAY_TANGENT] != null:
		var tangents: PackedFloat32Array = arrays[Mesh.ARRAY_TANGENT]
		for index in range(0, tangents.size() - 3, 4):
			var tangent := (to_scene.basis * Vector3(tangents[index], tangents[index + 1], tangents[index + 2])).normalized()
			tangents[index] = tangent.x
			tangents[index + 1] = tangent.y
			tangents[index + 2] = tangent.z
			if mirrored:
				tangents[index + 3] = -tangents[index + 3]
		arrays[Mesh.ARRAY_TANGENT] = tangents
	# A mirrored part turns its triangles inside out: wind them back.
	if mirrored:
		for start in range(0, indices.size() - 2, 3):
			var second := indices[start + 1]
			indices[start + 1] = indices[start + 2]
			indices[start + 2] = second
	arrays[Mesh.ARRAY_INDEX] = indices


static func _append(into: Array, from: Array) -> void:
	var offset: int = (into[Mesh.ARRAY_VERTEX] as PackedVector3Array).size()
	for channel in range(Mesh.ARRAY_MAX):
		if from[channel] == null or channel == Mesh.ARRAY_INDEX:
			continue
		var joined = into[channel]
		joined.append_array(from[channel])
		into[channel] = joined
	var indices: PackedInt32Array = into[Mesh.ARRAY_INDEX]
	for index in from[Mesh.ARRAY_INDEX]:
		indices.append(index + offset)
	into[Mesh.ARRAY_INDEX] = indices


# Equal for materials that draw the same, whatever they are called. Donor files
# often repeat one material, and its texture, once per part.
static func _material_key(material: Material) -> String:
	if material == null:
		return "none"
	var values := [material.get_class()]
	for property in material.get_property_list():
		if not (int(property.usage) & PROPERTY_USAGE_STORAGE) or String(property.name).begins_with("resource_"):
			continue
		var value = material.get(property.name)
		if value is Resource:
			var path: String = (value as Resource).resource_path
			value = FileAccess.get_md5(path) if FileAccess.file_exists(path) else str((value as Resource).get_instance_id())
		values.append("%s=%s" % [property.name, var_to_str(value)])
	return "|".join(PackedStringArray(values))


static func _build_mesh(surfaces: Array) -> ArrayMesh:
	var importer := ImporterMesh.new()
	for surface in surfaces:
		var material: Material = surface.material
		importer.add_surface(Mesh.PRIMITIVE_TRIANGLES, surface.arrays, [], {}, material, material.resource_name if material != null else "", surface.flags)
	importer.generate_lods(60.0, 25.0, [])
	var mesh := importer.get_mesh()
	mesh.shadow_mesh = _shadow_mesh(importer)
	return mesh


# Positions only, shared between triangles that differ just in shading, with the
# same LODs as the drawn mesh.
static func _shadow_mesh(importer: ImporterMesh) -> ArrayMesh:
	var shadow := ArrayMesh.new()
	for surface in range(importer.get_surface_count()):
		var arrays := importer.get_surface_arrays(surface)
		var seen := {}
		var vertices := PackedVector3Array()
		var remap := PackedInt32Array()
		for vertex in arrays[Mesh.ARRAY_VERTEX]:
			if not seen.has(vertex):
				seen[vertex] = vertices.size()
				vertices.append(vertex)
			remap.append(seen[vertex])
		var lods := {}
		for lod in range(importer.get_surface_lod_count(surface)):
			lods[importer.get_surface_lod_size(surface, lod)] = _remapped(importer.get_surface_lod_indices(surface, lod), remap)
		var positions := []
		positions.resize(Mesh.ARRAY_MAX)
		positions[Mesh.ARRAY_VERTEX] = vertices
		positions[Mesh.ARRAY_INDEX] = _remapped(arrays[Mesh.ARRAY_INDEX], remap)
		shadow.add_surface_from_arrays(Mesh.PRIMITIVE_TRIANGLES, positions, [], lods)
	return shadow


static func _remapped(indices: PackedInt32Array, remap: PackedInt32Array) -> PackedInt32Array:
	var result := PackedInt32Array()
	result.resize(indices.size())
	for index in range(indices.size()):
		result[index] = remap[indices[index]]
	return result
