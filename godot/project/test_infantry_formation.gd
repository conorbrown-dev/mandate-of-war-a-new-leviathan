extends SceneTree

## Infantry formations are drawn as blocks of soldier figures that thin as the
## unit takes losses. Checks the real pipeline (visual registry, unit data, the
## Sketchfab soldier model), not a mock.

const RegistryScript = preload("res://visual_definition_registry.gd")
const VisualRootScript = preload("res://unit_visual_root.gd")
const UnitCatalog := preload("res://unit_catalog.gd")
const NatoMapSymbol := preload("res://nato_map_symbol.gd")

var checks := 0
var failures := 0


func check(condition: bool, label: String) -> void:
	checks += 1
	if not condition:
		failures += 1
		print("FAIL: ", label)


func _init() -> void:
	call_deferred("_run")


func _run() -> void:
	var infantry := {}
	for unit_type in UnitCatalog.units():
		var data: Dictionary = UnitCatalog.units()[unit_type]
		if int(data.get("soldiers", 0)) > 0:
			infantry[unit_type] = data
	check(infantry.size() == 9, "nine infantry unit types (%d)" % infantry.size())

	var registry = RegistryScript.new()
	check(registry.load_definitions(), "the visual registry loads")
	var figure := InfantryFormation.load_figure("res://assets/source_3d/reference_models/infantry_rts_soldier.glb", 1, 2.0)
	check(not figure.is_empty(), "the soldier model loads and yields a figure")
	if figure.is_empty():
		print("INFANTRY_FORMATION checks=%d failures=%d" % [checks, failures])
		quit(1)
		return
	check(int(figure.triangles) > 2000 and int(figure.triangles) < 3500, "lod rank 1 is the 2.7k-triangle mesh (%d)" % int(figure.triangles))
	var lod0 := InfantryFormation.load_figure("res://assets/source_3d/reference_models/infantry_rts_soldier.glb", 0, 2.0)
	var lod2 := InfantryFormation.load_figure("res://assets/source_3d/reference_models/infantry_rts_soldier.glb", 2, 2.0)
	check(int(lod0.triangles) > int(figure.triangles) and int(figure.triangles) > int(lod2.triangles), "lod ranks run from most to least detailed")
	var bounds := AABB()
	var mesh_box: AABB = (figure.mesh as Mesh).get_aabb()
	for endpoint in range(8):
		var point: Vector3 = (figure.transform as Transform3D) * mesh_box.get_endpoint(endpoint)
		bounds = AABB(point, Vector3.ZERO) if endpoint == 0 else bounds.expand(point)
	check(absf(bounds.size.y - 2.0) < 0.05, "a figure stands 2 m tall (%.2f)" % bounds.size.y)
	check(absf(bounds.position.y) < 0.05, "a figure's feet are on the ground (%.2f)" % bounds.position.y)
	check(bounds.size.x < 2.5 and bounds.size.z < 2.5, "a figure is person-shaped, not a laid-out pack (%s)" % str(bounds.size))

	var previous_figures := 0
	for unit_type in infantry:
		var data: Dictionary = infantry[unit_type]
		var wrapper = VisualRootScript.new()
		root.add_child(wrapper)
		var ok: bool = wrapper.configure(registry, String(data.visual_id), Color.BLUE)
		check(ok, "%s: its visual is defined" % data.name)
		check(wrapper.configure_formation(int(data.figures), int(data.soldiers), float(data.footprint_radius), Color.BLUE), "%s: figures are built" % data.name)
		check(wrapper.has_formation() and wrapper.formation_figure_count() == int(data.figures), "%s: draws %d figures" % [data.name, int(data.figures)])
		check(wrapper.formation_figures_shown() == int(data.figures), "%s: starts at full strength" % data.name)
		wrapper.set_formation_strength(0.5)
		check(wrapper.formation_figures_shown() == int(ceil(0.5 * float(data.figures))), "%s: half strength shows half the figures" % data.name)
		wrapper.set_formation_strength(0.01)
		check(wrapper.formation_figures_shown() == 1, "%s: one figure stays while any strength remains" % data.name)
		wrapper.set_formation_strength(0.0)
		check(wrapper.formation_figures_shown() == 0, "%s: no figures at zero strength" % data.name)
		wrapper.set_formation_strength(1.0)
		check(wrapper.formation_figures_shown() == int(data.figures), "%s: figures are restored at full strength" % data.name)
		var node := wrapper.get_node("ModelRoot/Formation/Figures") as MultiMeshInstance3D
		check(node != null and node.multimesh.instance_count == int(data.figures), "%s: one MultiMesh holds every figure" % data.name)
		if node != null:
			check(node.layers == wrapper.model_layer(), "%s: figures are on the unit-model layer" % data.name)
		wrapper.queue_free()
		previous_figures = int(data.figures)

	# A company is a handful of figures; a division is many, and the block grows.
	var company := _find(infantry, "ELITE_PRECISION", "company")
	var division := _find(infantry, "ELITE_PRECISION", "division")
	check(int(division.figures) > int(company.figures), "a division draws more figures than a company")
	check(int(division.figures) * 100 / int(division.soldiers) < 5, "figures are a small fraction of a division's soldiers")

	# Layout: deterministic, inside the footprint, and thinned figures are scattered.
	var slots := InfantryFormation.layout(48, 30.0)
	check(slots.size() == 48, "layout gives every figure a place")
	check(slots == InfantryFormation.layout(48, 30.0), "layout is deterministic")
	var farthest := 0.0
	for slot in slots:
		farthest = maxf(farthest, Vector2(slot.x, slot.z).length())
	check(farthest <= 30.0 * 1.2, "the block fits its footprint (%.1f m of 30)" % farthest)
	var first_half_rows := {}
	for index in range(24):
		first_half_rows[int(round(slots[index].z))] = true
	check(first_half_rows.size() > 3, "the first half of the figures is scattered through the block, not one rank")

	# Map symbol: APP-6 infantry, with the unit-size mark above.
	for unit_type in infantry:
		var data: Dictionary = infantry[unit_type]
		var symbol := NatoMapSymbol.describe(int(unit_type), false)
		check(String(symbol.function) == "infantry", "%s: map function is infantry" % data.name)
		check(String(symbol.echelon) == String(data.echelon), "%s: map echelon mark is %s" % [data.name, data.echelon])
	check(NatoMapSymbol.describe(0, false).echelon == "", "a tank has no echelon mark")

	print("INFANTRY_FORMATION checks=%d failures=%d" % [checks, failures])
	quit(1 if failures > 0 else 0)


func _find(infantry: Dictionary, faction: String, echelon: String) -> Dictionary:
	for unit_type in infantry:
		var data: Dictionary = infantry[unit_type]
		if String(data.faction) == faction and String(data.echelon) == echelon:
			return data
	return {}
