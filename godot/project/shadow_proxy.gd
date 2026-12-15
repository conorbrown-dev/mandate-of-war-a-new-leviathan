extends RefCounted

## A model with several materials costs a draw call for each of them in every
## shadow cascade, although a shadow needs no material. Such a mesh stops casting
## and gets a one-surface copy of its geometry that only casts the shadow.

const NODE_NAME := "ShadowProxy"

# Source mesh and transparent-surface choice -> proxy mesh, or null for none.
static var _meshes := {}


static func apply(model: Node) -> void:
	for node in model.find_children("*", "MeshInstance3D", true, false):
		_apply_to(node as MeshInstance3D)


static func _apply_to(part: MeshInstance3D) -> void:
	var source := part.mesh as ArrayMesh
	if source == null or part.skin != null or source.get_blend_shape_count() > 0 \
			or part.cast_shadow != GeometryInstance3D.SHADOW_CASTING_SETTING_ON \
			or part.material_override != null:
		return
	# Glass lets light through; everything else, cut-outs included, casts.
	var casting := PackedInt32Array()
	var double_sided := false
	for surface in range(source.get_surface_count()):
		var material := part.get_active_material(surface) as BaseMaterial3D
		if material != null:
			if material.transparency == BaseMaterial3D.TRANSPARENCY_ALPHA or material.albedo_color.a < 1.0:
				continue
			double_sided = double_sided or material.cull_mode == BaseMaterial3D.CULL_DISABLED
		casting.append(surface)
	if casting.size() < 2:
		return
	var key := [source.get_rid(), casting, double_sided]
	if not _meshes.has(key):
		_meshes[key] = _merged(source, casting, double_sided)
	if _meshes[key] == null:
		return
	var proxy := MeshInstance3D.new()
	proxy.name = NODE_NAME
	proxy.mesh = _meshes[key]
	proxy.layers = part.layers
	proxy.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_SHADOWS_ONLY
	proxy.lod_bias = part.lod_bias
	part.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	part.add_child(proxy)


static func _merged(source: ArrayMesh, surfaces: PackedInt32Array, double_sided: bool) -> ArrayMesh:
	var vertices := PackedVector3Array()
	var normals := PackedVector3Array()
	var indices := PackedInt32Array()
	for surface in surfaces:
		if source.surface_get_primitive_type(surface) != Mesh.PRIMITIVE_TRIANGLES:
			return null
		var arrays := source.surface_get_arrays(surface)
		var points: PackedVector3Array = arrays[Mesh.ARRAY_VERTEX]
		if arrays[Mesh.ARRAY_NORMAL] == null:
			return null
		var first := vertices.size()
		vertices.append_array(points)
		normals.append_array(arrays[Mesh.ARRAY_NORMAL])
		if arrays[Mesh.ARRAY_INDEX] == null:
			for index in range(points.size()):
				indices.append(first + index)
		else:
			for index in arrays[Mesh.ARRAY_INDEX]:
				indices.append(first + index)
	var arrays := []
	arrays.resize(Mesh.ARRAY_MAX)
	arrays[Mesh.ARRAY_VERTEX] = vertices
	arrays[Mesh.ARRAY_NORMAL] = normals
	arrays[Mesh.ARRAY_INDEX] = indices
	var material := StandardMaterial3D.new()
	if double_sided:
		material.cull_mode = BaseMaterial3D.CULL_DISABLED
	var importer := ImporterMesh.new()
	importer.add_surface(Mesh.PRIMITIVE_TRIANGLES, arrays, [], {}, material)
	# The shadow pass picks a level of detail as the visible model does.
	importer.generate_lods(25.0, 60.0, [])
	return importer.get_mesh()
