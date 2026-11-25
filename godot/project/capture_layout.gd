extends SceneTree
## Starts the Broken Strait skirmish and prints the world layout the game produced:
## public roads, civilian buildings, power feeders. One line, `LAYOUT {json}`, so two
## versions of the generator can be compared (tools/layout_report.py).
##   godot --headless --path godot/project --script res://capture_layout.gd


func _initialize() -> void:
	_run.call_deferred()


func _run() -> void:
	var view: Node = load("res://main.tscn").instantiate()
	root.add_child(view)
	await process_frame
	await process_frame
	view._on_start_skirmish_pressed()
	for _frame in range(3):
		await process_frame
	var extension: Object = view.extension
	var roads: Array = []
	var packed: PackedFloat32Array = extension.call("get_road_segments")
	for index in range(0, packed.size() - 5, 6):
		roads.append([packed[index + 1], packed[index + 2], packed[index + 3], packed[index + 4]])
	var buildings: Array = []
	for position: Vector2 in view.civilian_building_positions:
		buildings.append([position.x, position.y])
	var grid: Dictionary = extension.call("power_grid_state", 0)
	var layout := {
		"roads": roads,
		"buildings": buildings,
		"building_count": int(view.civilian_building_instance_count),
		"public_road_count": int(view.public_road_count),
		"feeder_count": int(view.power_feeder_count),
		"power_nodes": (grid.get("nodes", []) as Array).size(),
		"power_lines": (grid.get("lines", []) as Array).size(),
		"map_size_km": int(view.map_size_km),
	}
	print("LAYOUT ", JSON.stringify(layout))
	view.queue_free()
	await process_frame
	quit(0)
