extends SceneTree

const UiIconRegistry = preload("res://ui/icons/ui_icon_registry.gd")

var checks := 0
var failures := 0

func check(condition: bool, reason: String) -> void:
	checks += 1
	if not condition:
		push_error(reason)
		failures += 1

func terrain_point(view: Node, world: Vector2) -> Vector3:
	return Vector3(world.x, view._terrain_height_at(world.x, world.y), world.y)

func aim_camera_at(view: Node, world: Vector2) -> void:
	view.camera_target = terrain_point(view, world)
	view.camera_distance = 420.0
	view.target_camera_distance = 420.0
	view._update_camera(1.0)

func _initialize() -> void:
	_run.call_deferred()

func _run() -> void:
	var view: Node3D = load("res://main.tscn").instantiate()
	root.add_child(view)
	await process_frame

	check(not view.scenario_definition.is_empty(), "validated scenario reaches the menu")
	check(view._scenario_unit_count(view.scenario_definition.player) == 1, "scenario declares the player start")
	check(view._scenario_unit_count(view.scenario_definition.ai) == 1, "scenario declares the AI start")
	check(view.terrain_world_width == 40000.0 and view.terrain_world_height == 40000.0, "starting theater is a 40 km by 40 km battlefield")
	check(view.camera.far >= 120000.0, "camera far plane covers the full theater at strategic zoom")
	var battlefield_environment: WorldEnvironment = view.get_node("WorldEnvironment")
	check(battlefield_environment.environment != null and battlefield_environment.environment.background_mode == Environment.BG_SKY and battlefield_environment.environment.fog_enabled, "battlefield scene uses a sky and distance fog instead of the editor clear color")
	var battlefield_light: DirectionalLight3D = view.get_node("DirectionalLight3D")
	check(battlefield_light.shadow_enabled and battlefield_light.light_energy > 1.0, "battlefield lighting has directional shadows and authored sunlight")
	var moon_light: DirectionalLight3D = view.get_node("MoonLight3D")
	check(moon_light.shadow_enabled and not moon_light.visible, "battlefield scene has a shadow-casting moon light reserved for nighttime")
	check(view.terrain_view.mesh is ArrayMesh and view.terrain_view.mesh.get_surface_count() == 1, "one generated heightmap mesh is visible")
	var terrain_bounds: AABB = view.terrain_view.mesh.get_aabb()
	check(terrain_bounds.size.x > 630.0 and terrain_bounds.size.z > 630.0 and terrain_bounds.size.y > 1.0, "terrain is map-scale and visibly non-flat")
	check(terrain_bounds.size.x > 39000.0 and terrain_bounds.size.z > 39000.0 and terrain_bounds.size.y > 1200.0, "terrain includes visible mountain-scale elevation")
	check(not view.west_landmass.visible and not view.east_landmass.visible, "heightmap replaces fallback landmass planes without duplicates")
	check(view.terrain_view.material_override is ShaderMaterial, "terrain uses the textured shader material")
	var terrain_material: ShaderMaterial = view.terrain_view.material_override
	check(terrain_material.get_shader_parameter("ocean_texture") != null and terrain_material.get_shader_parameter("grassland_texture") != null, "terrain shader has ocean and grassland texture assets")
	check(terrain_material.get_shader_parameter("forest_texture") != null and terrain_material.get_shader_parameter("mud_texture") != null and terrain_material.get_shader_parameter("rocky_texture") != null, "terrain shader binds imported forest, mud, and rocky surfaces")
	check(float(terrain_material.get_shader_parameter("water_wave_speed")) > 0.0 and float(terrain_material.get_shader_parameter("water_wave_height")) > 0.0, "terrain water has authored animated current and wave-height parameters")
	check(is_equal_approx(float(terrain_material.get_shader_parameter("terrain_brightness")), 0.93 / 0.72) and is_equal_approx(float(terrain_material.get_shader_parameter("terrain_daylight")), 1.0) and float(terrain_material.get_shader_parameter("terrain_ambient_fill")) > 0.0 and terrain_material.get_shader_parameter("fog_beacon_lights") != null and is_equal_approx(float(terrain_material.get_shader_parameter("texture_tiling")), 384.0), "terrain shader exposes daytime, local floodlight illumination, and tactical-scale texture tiling")
	var tactical_tree_count := 0
	var strategic_tree_count := 0
	var tree_grounded: bool = view.forest_tree_root_depths.size() == view.forest_tree_positions.size()
	for tree_view in view.tactical_tree_views:
		tactical_tree_count += tree_view.multimesh.instance_count
	for root_depth_value in view.forest_tree_root_depths:
		tree_grounded = tree_grounded and float(root_depth_value) >= -0.15 and float(root_depth_value) <= 0.02
	for tree_view in view.strategic_tree_views:
		strategic_tree_count += tree_view.multimesh.instance_count
	check(view.tactical_tree_views.size() == 3 and tactical_tree_count == 960 and view.terrain_trees.multimesh.mesh.get_surface_count() >= 1, "terrain uses the three user-supplied GLB variants in batched tactical forest groups")
	check(view.forest_cluster_centers.size() == 9 and view.forest_tree_positions.size() == 960 and view.forest_tree_variant_indices.size() == 960 and strategic_tree_count == tactical_tree_count / 2, "default skirmish distributes the varied user trees across large deterministic clusters and half-density strategic groups")
	check(tree_grounded, "the lowest imported oak vertices embed only slightly beneath the heightmap")
	view.camera_distance = 7000.0
	view._sync_tree_lod()
	check(view.strategic_trees.visible and not view.terrain_trees.visible, "strategic zoom switches to the lower-cost tree representation")
	view.camera_distance = 1500.0
	view._sync_tree_lod()
	check(view.terrain_trees.visible and not view.strategic_trees.visible, "tactical zoom restores detailed tree models")
	check(view.forest_landmarks.get_child_count() == 24, "opening view has visible forest silhouettes on both landmasses")
	var center_screen := view.get_viewport().get_visible_rect().get_center()
	var terrain_cursor_target: Vector2 = view._screen_to_world(center_screen)
	var terrain_cursor_projection: Vector2 = view.camera.unproject_position(Vector3(terrain_cursor_target.x, view._terrain_height_at(terrain_cursor_target.x, terrain_cursor_target.y), terrain_cursor_target.y))
	check(terrain_cursor_projection.distance_to(center_screen) < 3.0, "terrain build ray follows the cursor instead of the distant flat-world plane")

	view._on_start_skirmish_pressed()
	check(view.match_started, "menu starts the native skirmish")
	check(bool(view.extension.call("validate_structure_placement", 0, -16500.0, -1500.0)), "native structure validator accepts a clear land footprint")
	check(not bool(view.extension.call("validate_structure_placement", 0, 0.0, 0.0)), "native structure validator rejects the theater water channel")
	check(view.command_hud.visible, "tactical command HUD appears after the skirmish starts")
	check(UiIconRegistry.get_icon_path(&"resource.material") == "res://assets/ui/icons/resources/material.svg", "resource HUD uses the semantic material icon")
	check(view.command_hud.snapshot.get("hover_title", "") == "TACTICAL INSPECT", "bottom inspection strip has a stable tactical empty state")
	check(not view.territory_debug_label.visible, "centered territory diagnostic is hidden from the tactical battlefield")
	check(not view.debug_panel.visible and not view.help_label.visible, "legacy debug and help overlays do not crowd the tactical HUD")
	var f8 := InputEventKey.new()
	f8.pressed = true
	f8.keycode = KEY_F8
	view._unhandled_input(f8)
	check(view.debug_panel.visible, "F8 opens the developer environment panel")
	check(view.environment_debug_weather_option != null and view.environment_debug_day_button != null and view.environment_debug_night_button != null, "developer environment panel exposes weather and day/night controls")
	view._apply_environment_weather("STORM")
	check(view.battlefield_environment.environment.fog_density > 0.000018, "storm weather increases battlefield fog")
	view._apply_environment_weather("CLEAR")
	check(view.battlefield_light.light_energy > 1.85 and float(terrain_material.get_shader_parameter("terrain_daylight")) > 1.0 and float(terrain_material.get_shader_parameter("terrain_ambient_fill")) >= 0.28, "clear daytime weather restores strong overhead sunlight, terrain daylight, and shadow fill")
	view._apply_time_of_day("NIGHTTIME")
	check(not battlefield_light.visible and moon_light.visible and view.battlefield_environment.environment.ambient_light_energy < 0.72, "nighttime switches from sunlight to moonlight and lowers ambient fill")
	var war_fog_slider := view.environment_debug_sliders.get("war_fog") as HSlider
	var fog_material := view.fog_view.material_override as ShaderMaterial
	check(war_fog_slider != null and is_equal_approx(float(fog_material.get_shader_parameter("fog_strength")), 0.33), "the debug panel has a fog of war slider that starts at the default darkness")
	war_fog_slider.value = 0.3
	check(is_equal_approx(float(fog_material.get_shader_parameter("fog_strength")), 0.3), "moving the fog of war slider changes the fog overlay darkness")
	view._reset_environment_debug()
	check(is_equal_approx(view.environment_debug_brightness, 0.93), "resetting the debug panel restores the tuned map brightness")
	view._unhandled_input(f8)
	check(is_equal_approx(float(fog_material.get_shader_parameter("fog_strength")), 0.33), "resetting the debug panel restores the default fog of war darkness")
	check(not view.debug_panel.visible, "F8 closes the developer environment panel")
	check(view.player_entity_ids.size() == 1 and view.ai_entity_ids.size() == 1 and view.player_entity_ids[0] == view._player_engineer_id(), "each side starts with a visible Field Engineer while production bases stay presentation-hidden")
	check(view.prototype_visual_views.size() == 2, "each opening Field Engineer receives its registered imported model")
	check(view.material_site_state.size() == 4 and view.fuel_depot_state.size() == 6 and view.resource_sites.get_child_count() == 0 and view.extension.call("economy_get_resource_node_count") == 10, "four material facilities and six fuel depots are registered, and fog of war hides every one until it is seen")
	check(view.civilian_building_instance_count >= 20 and view.civilian_buildings.get_child_count() >= 20, "civilian dressing creates clustered building models")
	var civilian_land_only := true
	var first_civilian_position := Vector3.INF
	var civilian_model_types := {}
	for civilian_group in view.civilian_buildings.get_children():
		for model_type in ["residential", "warehouse", "office_tower", "water_tower"]:
			if civilian_group.name.begins_with("Civilian_%s_" % model_type):
				civilian_model_types[model_type] = true
				check(civilian_group.get_child_count() > 0 and civilian_group.get_child(0) is Node3D, "civilian %s uses an imported 3D model" % model_type)
	check(civilian_model_types.size() == 4, "residential, warehouse, office and water-tower models appear in the scene")
	for civilian_position in view.civilian_building_positions:
		if first_civilian_position == Vector3.INF:
			first_civilian_position = Vector3(civilian_position.x, 0.0, civilian_position.y)
		civilian_land_only = civilian_land_only and absf(civilian_position.x) > 5500.0
	check(civilian_land_only, "civilian buildings are authored on walkable land only")
	check(first_civilian_position != Vector3.INF and not bool(view.extension.call("is_land_position", first_civilian_position.x, first_civilian_position.z)) and bool(view.extension.call("is_land_position", first_civilian_position.x, first_civilian_position.z + 3000.0)), "civilian building footprints block local ground navigation without sealing the wider route")
	var first_model: Node3D = view.prototype_visual_views.get(view.player_entity_ids[0], null)
	check(first_model != null and first_model.get_node("ModelRoot").get_child_count() > 0, "Field Engineer has an imported visual model")
	check(first_model != null and first_model.get_node("StrategicZoomVisual").mesh != null, "Field Engineer has a generated strategic icon")
	var engineer_terrain_height: float = float(view._terrain_height_at(first_model.global_position.x, first_model.global_position.z)) if first_model != null else 0.0
	var engineer_model_bottom: float = first_model.global_position.y + float(first_model.call("model_bottom_height")) if first_model != null else INF
	check(first_model != null and absf(engineer_model_bottom - engineer_terrain_height - 0.05) < 0.02, "Field Engineer model bottom stays five centimeters above the rendered terrain")
	view.camera_distance = 550.0
	view._sync_unit_transforms()
	check(first_model != null and first_model.get_node("ModelRoot").visible, "zooming in past the strategic marker threshold restores the engineer model")
	view._update_hud()
	check(not view.command_hud.snapshot.is_empty() and view.command_hud.snapshot.get("friendly", 0) == 1, "HUD receives live friendly-force telemetry")
	var tactical_hud: Dictionary = view.command_hud.snapshot
	check(String(tactical_hud.get("materials", "")).contains("/") and String(tactical_hud.get("fuel", "")).contains("/") and String(tactical_hud.get("power", "")).contains("MW") and String(tactical_hud.get("power_reserve", "")).contains("RESERVE") and not tactical_hud.has("research"), "HUD consumes canonical Materials, Fuel, and Power without a tactical Research balance")
	view._set_selected(view.player_entity_ids[0], true)
	view._update_hud()
	check(view.command_hud.snapshot.get("selected", 0) == 1, "HUD updates selection context")
	view.hover_context = {"key": "unit:%d" % view.player_entity_ids[0], "title": "FRIENDLY // ENGINEERING VEHICLE", "detail": "INTEGRITY 100 / 100", "accent": Color("#7ad99b")}
	view._update_hud()
	check(view.command_hud.snapshot.get("hover_title", "") == "FRIENDLY // ENGINEERING VEHICLE" and view.command_hud.snapshot.get("hover_detail", "") == "INTEGRITY 100 / 100", "bottom inspection strip receives stable hovered-unit context")
	var engineer_hud_state: Dictionary = view.extension.call("get_hud_state", 0, int(view.commander_ids.get(0, -1)), view.player_entity_ids[0], 0.0, 0.0, false)
	var engineer_off_road_state: PackedFloat32Array = engineer_hud_state.get("selected_off_road", PackedFloat32Array())
	check(engineer_off_road_state.size() == 3 and view.command_hud.snapshot.get("off_road_speed_multiplier", -1.0) >= 0.0 and "WEAR" in String(view.command_hud.snapshot.get("selection_detail", "")), "selected ground units expose off-road wear and speed telemetry")
	var pan_key := InputEventKey.new()
	pan_key.pressed = true
	pan_key.keycode = KEY_A
	view._unhandled_input(pan_key)
	check(view.build_mode_type == -1, "A remains a camera-pan key and never arms construction")
	var yaw_before: float = view.tactical_camera_yaw
	view._rotate_camera_facing(-1.0, 0.5)
	check(view.tactical_camera_yaw < yaw_before, "Q-facing camera rotation turns the tactical view left")
	view.tactical_camera_yaw = PI * 0.5
	var forward_at_east := Vector2(sin(view.tactical_camera_yaw), cos(view.tactical_camera_yaw))
	check(forward_at_east.distance_to(Vector2.RIGHT) < 0.001, "camera movement forward follows the current tactical yaw")
	var build_catalog_view: Control = view.command_hud.get("build_catalog_view")
	await process_frame
	var catalog_entries: Array = build_catalog_view.get("_entries")
	var representative_entry: Dictionary = catalog_entries[0] if not catalog_entries.is_empty() else {}
	var representative_button: Button = representative_entry.get("button")
	check(representative_button != null and representative_button.custom_minimum_size.y >= 52.0, "Build catalog entries are exposed through readable themed controls")
	var representative_cost: Control = representative_button.get_node_or_null("ResourceCosts/MassCost") if representative_button != null else null
	var representative_cost_label: Label = representative_cost.get_child(1) as Label if representative_cost != null else null
	check(representative_button != null and String(representative_entry.get("name", "")).to_upper() in representative_button.text and representative_cost_label != null and representative_cost_label.text == "%.0f" % float(representative_entry.get("material", -1.0)), "Node-based build catalog keeps blueprint identity and Materials cost legible in every card")
	check(first_model.get_node_or_null("SelectionVisual") == null, "selection relies on the persistent range envelopes instead of a redundant yellow hex")
	check(first_model.get_node("ModelRoot").get_child_count() > 0, "selection leaves the Field Engineer imported model intact")
	view._clear_selection()
	var click_position: Vector2 = view.camera.unproject_position(view._entity_world_position(view.player_entity_ids[0]))
	view.selecting = true
	view.selection_start = click_position
	view._finish_selection(click_position)
	check(view.selected_ids.size() == 1 and view.player_entity_ids.has(view.selected_ids[0]), "single-click selection acquires a player unit")
	check(view.command_hud.snapshot.get("unit_name", "") != "" and float(view.command_hud.snapshot.get("unit_max_health", -1.0)) > 0.0, "single-unit HUD exposes type and health")
	var engineer_id: int = view.player_entity_ids[0]
	var commander_id: int = int(view.commander_ids.get(0, -1))
	var stores_before: Array = view.extension.call("economy_get_tactical_resources", commander_id)
	view.extension.call("update_simulation", 50.0)
	var stores_after: Array = view.extension.call("economy_get_tactical_resources", commander_id)
	# Materials and fuel are the first four entries; power (the last three) comes
	# from the scenario power grid, not from the production base.
	check(stores_after.slice(0, 4) == stores_before.slice(0, 4), "hidden production base has no automatic local resource income")
	var neutral_site: Dictionary = view.material_site_state[900]
	var materials_before_claim := float(stores_after[0])
	var camera_target_before_sites: Vector3 = view.camera_target
	var camera_distance_before_sites: float = view.camera_distance
	aim_camera_at(view, neutral_site.position)
	view._set_material_order_mode(1)
	view._issue_material_site_order(view.camera.unproject_position(terrain_point(view, neutral_site.position)))
	view.extension.call("update_simulation", 50.0)
	view._sync_fuel_supply()
	var materials_after_claim: Array = view.extension.call("economy_get_tactical_resources", commander_id)
	# A site changes hands when the engineer gets there (native test
	# resource_sites_transfer_shared_materials_and_can_be_destroyed), not on the click.
	check(int(view.material_site_state[900].owner) == -1 and bool(view.material_site_state[900].capturing), "the Field Engineer is sent to capture a neutral facility; the order alone does not take it")
	check(float(materials_after_claim[0]) <= materials_before_claim, "and it pays no Materials before the engineer arrives")
	var engineer_target: Array = view.extension.call("get_unit_waypoints", PackedInt32Array([view._player_engineer_id()]), 0)
	check(engineer_target.size() == 1 and (engineer_target[0] as PackedVector2Array).size() > 0 and (engineer_target[0] as PackedVector2Array)[-1].distance_to(neutral_site.position) < 40.0, "the engineer drives to the facility")
	var enemy_site: Dictionary = view.material_site_state[902]
	aim_camera_at(view, enemy_site.position)
	view._set_material_order_mode(2)
	view._issue_material_site_order(view.camera.unproject_position(terrain_point(view, enemy_site.position)))
	await process_frame
	view.camera_target = camera_target_before_sites
	view.camera_distance = camera_distance_before_sites
	view.target_camera_distance = camera_distance_before_sites
	view._update_camera(1.0)
	check(bool(view.material_site_state[902].destroyed) and view.resource_sites.get_node_or_null("MaterialFacility_902") == null and view.extension.call("economy_get_resource_node_count") == 9, "commander can demolish an enemy material facility")
	# Forces are flown in, so with no airfield there is nowhere to land one.
	var materials_before_order: Array = view.extension.call("economy_get_tactical_resources", commander_id)
	view._order_commander_unit(0, Vector2.ZERO)
	view.extension.call("update_simulation", 50.0)
	view._update_hud()
	var refused_queue: Array = view.command_hud.snapshot.get("queue", [])
	var materials_after_order: Array = view.extension.call("economy_get_tactical_resources", commander_id)
	var order_delivery: Dictionary = view.extension.call("delivery_state", 0)
	check(refused_queue.is_empty() and (order_delivery.get("inbound", []) as Array).is_empty() and not bool(order_delivery.get("has_site", true)), "a ground force cannot be ordered before there is an airfield to land it")
	check(float(materials_after_order[0]) >= float(materials_before_order[0]), "the refused order cost nothing")
	var gated_catalog: Array = view.command_hud.snapshot.get("build_catalog", [])
	var gated_unit: Dictionary = {}
	for entry in gated_catalog:
		if int(entry.get("type", -1)) == 0:
			gated_unit = entry
	check(bool(gated_unit.get("delivered", false)) and not bool(gated_unit.get("available", true)) and String(gated_unit.get("reason", "")) == "AIRFIELD REQUIRED FOR REINFORCEMENTS", "the catalog says why: the airfield is required")
	if OS.get_environment("RTS_CAPTURE_SCREENSHOT") == "1":
		await RenderingServer.frame_post_draw
		var production_image := view.get_viewport().get_texture().get_image()
		check(production_image.save_png(OS.get_temp_dir().path_join("near-future-rts-presentation.png")) == OK, "GPU production HUD screenshot saved")
	view._set_selected(engineer_id, true)
	check(view._build_unit_catalog().is_empty() and view._build_unit_type_at_index(0) == -1, "the Field Engineer offers no units: forces are ordered from Strategic Command")
	var fighter_queue_before_airfield: Array = view.extension.call("get_hud_state", 0, commander_id, -1, 0.0, 0.0, false).get("production_queue", [])
	view._queue_commander_unit(9)
	var fighter_queue_after_airfield: Array = view.extension.call("get_hud_state", 0, commander_id, -1, 0.0, 0.0, false).get("production_queue", [])
	check(fighter_queue_after_airfield.size() == fighter_queue_before_airfield.size(), "runway aircraft cannot be queued before an airfield is online")
	var visibility_hex := first_model.get_node("VisibilityHex") as MeshInstance3D
	var radar_hex := first_model.get_node("RadarHex") as MeshInstance3D
	var attack_hex := first_model.get_node("AttackHex") as MeshInstance3D
	# Ground units' hexes are drawn merged per side and kind (range_envelopes contract).
	view.graphics_settings.prefs.show_all_ranges = true
	for _outline in range(6):
		view._update_range_envelopes()
	var player_outlines: Array = []
	for kind in ["VisibilityHex", "RadarHex", "AttackHex"]:
		var outline: MeshInstance3D = view.range_envelope_renderer.get_node_or_null("Envelope_0_%s" % kind)
		if outline != null and outline.mesh is ArrayMesh and outline.mesh.get_surface_count() > 0:
			player_outlines.append(outline)
	check(player_outlines.size() == 3 and not visibility_hex.visible and not radar_hex.visible and not attack_hex.visible, "the player's units show flat blue visibility, purple radar, and red attack curved line ranges, merged into one outline each")
	# The command post stands on the spawn point (-12500, 0) and structures may not
	# overlap it, so the airfield goes on the clear ground east of it.
	var requested_airfield_target := Vector2(-11500.0, 0.0)
	var airfield_target := requested_airfield_target
	check(bool(view.extension.call("validate_structure_placement", 2, airfield_target.x, airfield_target.y)), "Airfield placement accepts the exact cursor location on clear ground beside the command post")
	view._set_selected(engineer_id, true)
	view._order_commander_to_build(102, airfield_target)
	view.extension.call("update_simulation", 50.0)  # the simulation takes the order and works out where the engineer will stand
	view._sync_build_orders()
	var pending_airfield_order: Dictionary = view.pending_build_order
	check(not pending_airfield_order.is_empty() and (pending_airfield_order.get("target", Vector2.INF) as Vector2).distance_to(airfield_target) <= 0.01, "Airfield input preserves the exact cursor target without distant snapping")
	var airfield_site: Dictionary = view.extension.call("get_structure_site", 2, airfield_target.x, airfield_target.y)
	var airfield_approach: Vector2 = pending_airfield_order.get("approach", airfield_target)
	var approach_offset := (airfield_approach - airfield_target).abs()
	check(approach_offset.x >= float(airfield_site.get("clearance_x", INF)) or approach_offset.y >= float(airfield_site.get("clearance_y", INF)), "the engineer stops on clear ground outside the airfield footprint (%s from the site)" % [approach_offset])
	# This test places the airfield itself below, so call off the engineer's own build.
	view.extension.call("issue_stop_commands", PackedInt32Array([engineer_id]), 0)
	view.extension.call("update_simulation", 50.0)
	view._sync_build_orders()
	check(view.pending_build_order.is_empty(), "stopping the engineer calls off its build")
	check(view._queue_commander_structure(2, airfield_target), "Command Walker queues an airfield structure on land")
	for _tick in range(750):
		view.extension.call("update_simulation", 50.0)
		view._sync_new_entities()
	view._update_hud()
	check(view.extension.call("territory_get_installation_info", airfield_target.x, airfield_target.y).size() >= 6, "completed airfield is registered as an active tactical installation")
	var landing: Dictionary = view.extension.call("delivery_state", 0)
	check(bool(landing.get("has_site", false)), "the completed airfield becomes the landing site for forces")
	var funds_before_delivery: Array = view.extension.call("economy_get_tactical_resources", commander_id)
	var delivery_ids_before: PackedInt32Array = view.extension.call("get_entity_ids")
	view._order_commander_unit(0, Vector2.ZERO)
	view.extension.call("update_simulation", 50.0)
	view._update_hud()
	var inbound_forces: Array = view.extension.call("delivery_state", 0).get("inbound", [])
	var funds_after_delivery_order: Array = view.extension.call("economy_get_tactical_resources", commander_id)
	check(inbound_forces.size() == 1 and int(inbound_forces[0].type) == 0 and float(funds_after_delivery_order[0]) < float(funds_before_delivery[0]), "with an airfield, ordering a ground force pays for it and sends it")
	check(float(inbound_forces[0].remaining_ms) > 20000.0 and view.command_hud.snapshot.get("queue", []).is_empty(), "it spends its build time and a 20 second flight on the way, and is not built on the field")
	var mbt_ticks := 0
	while mbt_ticks < 2400 and (view.extension.call("delivery_state", 0).get("inbound", []) as Array).size() > 0:
		view.extension.call("update_simulation", 50.0)
		view._sync_new_entities()
		mbt_ticks += 1
	view.extension.call("update_simulation", 100.0)
	view._sync_new_entities()
	# A ground force arrives as one whole group, and every member joins the player's units.
	var delivered_group: PackedInt32Array = view.extension.call("get_whole_groups", PackedInt32Array([view.player_entity_ids[view.player_entity_ids.size() - 1]]), 0)
	check(delivered_group.size() > 1 and view.player_entity_ids.size() == 1 + delivered_group.size(), "the delivered force joins the player's units as one whole group")
	check((view.demo_unit_views.has(view.player_entity_ids[1]) or view.prototype_visual_views.has(view.player_entity_ids[1])) and view.demo_unit_views.size() + view.prototype_visual_views.size() >= 3, "the delivered unit receives a visible 3D model")
	var produced_position: PackedFloat32Array = view.extension.call("get_unit_position", view.player_entity_ids[1])
	var delivery_site := Vector2(float(landing.get("x", 0.0)), float(landing.get("y", 0.0)))
	check(produced_position.size() == 2 and Vector2(produced_position[0], produced_position[1]).distance_to(delivery_site) < 120.0, "the delivered unit stands at the landing site beside the airfield")
	# Clear ground west of the player's command post; the old target was the
	# enemy spawn, where the enemy command post now blocks construction.
	var beacon_target := Vector2(-13500.0, 0.0)
	var beacon_catalog: Array = view.extension.call("get_build_catalog", 0)
	var beacon_entry: Dictionary = beacon_catalog.filter(func(entry): return int(entry.get("type", -1)) == 103).front() if not beacon_catalog.filter(func(entry): return int(entry.get("type", -1)) == 103).is_empty() else {}
	check(beacon_entry.get("name", "") == "FLOODLIGHT" and float(beacon_entry.get("material", 0.0)) > 0.0, "Floodlight is an authoritative Materials build option")
	var beacon_queued: bool = view._queue_commander_structure(3, beacon_target)
	if beacon_queued:
		# The input path records this when the engineer reaches the site; the
		# direct harness call records the same presentation completion contract.
		view.pending_completed_structures.append({"type": 3, "target": beacon_target})
	check(beacon_queued, "Command Walker queues a Floodlight on land")
	for _tick in range(500):
		view.extension.call("update_simulation", 50.0)
		view._sync_new_entities()
	view._update_hud()
	var floodlight: Node3D = view.get_node_or_null("Built_Floodlight")
	check(floodlight != null and floodlight.get_node_or_null("Floodlight") is OmniLight3D and is_equal_approx((floodlight.get_node("Floodlight") as OmniLight3D).omni_range, 360.0) and is_equal_approx((floodlight.get_node("Floodlight") as OmniLight3D).light_energy, 6.0), "completed Floodlight creates a focused tactical light")
	var beacon_lighting: PackedVector4Array = terrain_material.get_shader_parameter("fog_beacon_lights")
	check(beacon_lighting.size() >= 1 and is_equal_approx(beacon_lighting[0].x, beacon_target.x) and is_equal_approx(beacon_lighting[0].y, beacon_target.y) and is_equal_approx(beacon_lighting[0].z, 360.0), "completed Floodlight publishes focused local ground illumination to the terrain shader")
	view._apply_time_of_day("NIGHTTIME")
	check((floodlight.get_node("Floodlight") as OmniLight3D).visible and float(terrain_material.get_shader_parameter("terrain_daylight")) < 0.5 and beacon_lighting[0].w > 1.0, "Floodlight remains active with independent terrain illumination at night")
	view._apply_time_of_day("DAYTIME")
	view._set_selected_structure(floodlight)
	var floodlight_label := floodlight.get_node_or_null("StructureStatus") as Label3D if floodlight != null else null
	check(floodlight_label != null and floodlight_label.visible and "FLOODLIGHT" in floodlight_label.text and "380" in floodlight_label.text, "selected structures show their name and committed Materials above the model")
	view._queue_commander_unit(9)
	view.extension.call("update_simulation", 50.0)
	view._update_hud()
	var production_queue: Array = view.command_hud.snapshot.get("queue", [])
	var active_build: Dictionary = production_queue[0] if not production_queue.is_empty() else {}
	check(int(active_build.get("type", -1)) == 9, "Command Walker queues the added fighter through the gameplay build path")
	check(float(active_build.get("remaining_seconds", 0.0)) > 0.0 and float(active_build.get("reserved_material", 0.0)) > 0.0, "production queue exposes remaining time and authoritative reserved resources")
	var build_catalog: Array = view.command_hud.snapshot.get("build_catalog", [])
	var catalog_types: Array[int] = []
	for entry in build_catalog:
		if not bool(entry.get("is_structure", false)):
			catalog_types.append(int(entry.get("type", -1)))
	# Frames from earlier builds are freed at the end of the frame.
	await process_frame
	check(catalog_types.has(9) and catalog_types.has(10) and catalog_types.has(11) and view.construction_frames.get_child_count() == 1, "the native catalog lists the fighter, VTOL, and patrol boat alongside the active queue")
	for _tick in range(410):
		view.extension.call("update_simulation", 50.0)
		view._sync_new_entities()
	# Aircraft are not grouped, so the fighter is the one unit after the delivered group.
	var fighter_id := int(view.player_entity_ids[view.player_entity_ids.size() - 1]) if view.player_entity_ids.size() == 2 + delivered_group.size() else -1
	var fighter_view: Node3D = view.prototype_visual_views.get(fighter_id, null)
	var fighter_model_root: Node3D = fighter_view.get_node_or_null("ModelRoot") if fighter_view != null else null
	check(view.player_entity_ids.size() == 2 + delivered_group.size() and (fighter_view != null or view.demo_unit_views.has(fighter_id)) and (fighter_model_root == null or fighter_model_root.get_child_count() > 0) and (fighter_model_root == null or fighter_model_root.get_child(0).name != "DevelopmentFallbackMesh"), "completed fighter joins the player force with its registered imported gameplay visual")
	view._clear_selection()
	var drag_bounds := Rect2(view.camera.unproject_position(view._entity_world_position(view.player_entity_ids[0])), Vector2.ZERO)
	for index in range(1, view.player_entity_ids.size()):
		drag_bounds = drag_bounds.expand(view.camera.unproject_position(view._entity_world_position(view.player_entity_ids[index])))
	drag_bounds = drag_bounds.grow(8.0)
	view.selecting = true
	view.selection_start = drag_bounds.position
	view._finish_selection(drag_bounds.end)
	var all_selected_are_player := true
	for entity_id in view.selected_ids:
		all_selected_are_player = all_selected_are_player and view.player_entity_ids.has(entity_id)
	check(view.selected_ids.size() >= 2 and all_selected_are_player, "drag-box selection acquires multiple player units")
	var fob_spawn := Vector2(-16500.0, -1500.0)
	var fob_engineer_id: int = view.extension.call("create_unit_with_type", fob_spawn.x, fob_spawn.y, 8, 0)
	check(fob_engineer_id > 0, "engineering-unit FOB fixture is created")
	view._register_presented_unit(fob_engineer_id, 8, 0, fob_spawn)
	view._clear_selection()
	view._set_selected(fob_engineer_id, true)
	var fob_target := Vector2(-16400.0, -1500.0)
	view.fob_build_mode = true
	aim_camera_at(view, fob_target)
	var fob_screen: Vector2 = view.camera.unproject_position(terrain_point(view, fob_target))
	view._order_fob(fob_screen)
	check(view.fob_build_target.distance_to(fob_target) <= 5.0, "FOB placement lands on the terrain under the cursor")
	view.extension.call("update_simulation", 50.0)
	view._update_hud()
	var fob_state: Array = view.command_hud.snapshot.get("fob_installation", [])
	check(fob_state.size() >= 6 and int(fob_state[3]) == 1 and float(fob_state[4]) > 0.0 and float(fob_state[4]) < 1.0, "FOB HUD reports authoritative construction progress")
	for _tick in range(200):
		view.extension.call("update_simulation", 50.0)
	view._update_hud()
	fob_state = view.command_hud.snapshot.get("fob_installation", [])
	check(fob_state.size() >= 6 and int(fob_state[2]) == 1 and int(fob_state[3]) == 0 and float(fob_state[4]) == 1.0, "FOB HUD reports completed active installation")
	check(String(view.command_hud.snapshot.get("fob_completion_notification", "")) == "FOB ONLINE  //  LOGISTICS LINK ESTABLISHED", "FOB HUD reports completion notification")
	var attacker_id := int(view.player_entity_ids[1])
	var enemy_spawn := fob_spawn + Vector2(0.0, 60.0)
	var enemy_id: int = view.extension.call("create_unit_with_type", enemy_spawn.x, enemy_spawn.y, 3, 1)
	check(enemy_id > 0, "enemy attack fixture is created")
	view._register_presented_unit(enemy_id, 3, 1, enemy_spawn)
	check(not view._is_unit_shown(enemy_id), "an enemy stays hidden until vision refreshes around it")
	for _tick in range(6):
		view.extension.call("update_simulation", 50.0)
	view._sync_vision()
	check(view._is_unit_shown(enemy_id), "an enemy beside a friendly unit is shown")
	view._clear_selection()
	view._set_selected(attacker_id, true)
	aim_camera_at(view, enemy_spawn)
	check(view._issue_attack_order(view.camera.unproject_position(terrain_point(view, enemy_spawn))) == enemy_id, "Ctrl+right-click attacks the enemy under the cursor")
	var far_site: Dictionary = view.material_site_state[901]
	var near_miss: Vector2 = far_site.position + Vector2(40.0, 0.0)
	aim_camera_at(view, far_site.position)
	view._set_material_order_mode(1)
	view._issue_material_site_order(view.camera.unproject_position(terrain_point(view, near_miss)))
	# A capture is under way from the order; the site changes hands on arrival.
	check(not bool(view.material_site_state[901].get("capturing", false)), "a site click 40 m away misses at normal zoom")
	view.camera_distance = 6000.0
	view.target_camera_distance = 6000.0
	view._update_camera(1.0)
	view._set_material_order_mode(1)
	view._issue_material_site_order(view.camera.unproject_position(terrain_point(view, near_miss)))
	view.extension.call("update_simulation", 50.0)
	view._sync_fuel_supply()
	check(bool(view.material_site_state[901].get("capturing", false)), "a site click 40 m away counts when zoomed far out")
	var graded_target := Vector2.INF
	var graded_cost := {}
	for grid_x in range(-40, 40):
		for grid_z in range(-40, 40):
			var candidate := Vector2(grid_x * 450.0, grid_z * 450.0)
			var candidate_site: Dictionary = view.extension.call("get_structure_site", 3, candidate.x, candidate.y)
			if graded_target == Vector2.INF and bool(candidate_site.get("earthworks", false)) and absf(HeightMap.presentation_land_mask(candidate.x, view.terrain_world_width, candidate.y) - 1.0) < 0.001 and absf(HeightMap.presentation_land_mask(candidate.x + 150.0, view.terrain_world_width, candidate.y + 150.0) - 1.0) < 0.001:
				graded_target = candidate
				graded_cost = candidate_site
	check(graded_target != Vector2.INF, "the theater has ground that needs earthworks")
	view._clear_selection()
	view._set_selected(view._player_engineer_id(), true)
	var edge_a: float = view._terrain_height_at(graded_target.x - 25.0, graded_target.y - 25.0)
	var edge_b: float = view._terrain_height_at(graded_target.x + 25.0, graded_target.y + 25.0)
	check(absf(edge_a - edge_b) > 1.0, "the earthworks site starts uneven")
	var stores_before_earthworks: Array = view.extension.call("economy_get_tactical_resources", commander_id)
	check(view._queue_commander_structure(3, graded_target), "steep ground accepts a structure with earthworks")
	view.pending_structure_position = Vector2.INF
	for _tick in range(int(float(graded_cost.get("seconds", 0.0)) * 20.0) + 5):
		view.extension.call("update_simulation", 50.0)
	view._update_hud()
	var stores_after_earthworks: Array = view.extension.call("economy_get_tactical_resources", commander_id)
	check(float(stores_after_earthworks[2]) < float(stores_before_earthworks[2]) - float(graded_cost.get("fuel", 0.0)) * 0.9, "earthworks burn fuel")
	check(absf(view._terrain_height_at(graded_target.x - 25.0, graded_target.y - 25.0) - view._terrain_height_at(graded_target.x + 25.0, graded_target.y + 25.0)) < 0.05, "the map shows flattened terrain once earthworks finish")
	check(not bool(view.extension.call("get_structure_site", 3, graded_target.x, graded_target.y).get("earthworks", true)), "the simulation treats the site as flat ground")
	var graded_grid := Vector2i(int((graded_target.x / view.terrain_world_width + 0.5) * 319.0), int((graded_target.y / view.terrain_world_height + 0.5) * 319.0))
	var terrain_colors: PackedColorArray = view.terrain_mesh_arrays[Mesh.ARRAY_COLOR]
	check(terrain_colors[graded_grid.y * 320 + graded_grid.x].g > 0.9, "levelled ground is painted as bare earth")
	var pad_edge := Vector2(-16500.0, -1500.0)
	# Sites snap to the build grid, so walk until the site snapped from the cursor is refused.
	var pad_site := func(at: Vector2) -> Dictionary: return view.extension.call("get_structure_site", 0, at.x, at.y)
	for _step in range(800):
		if not bool(pad_site.call(pad_edge).get("buildable", false)):
			break
		pad_edge.x -= 5.0
	check(not bool(pad_site.call(pad_edge).get("buildable", false)), "approximate build fixture finds an invalid location beside a valid one")
	var snapped_build: Vector2 = view._resolve_build_target(100, pad_edge)
	check(snapped_build != Vector2.INF and snapped_build.distance_to(pad_edge) <= view._click_tolerance_meters() and bool(view.extension.call("validate_structure_placement", 0, snapped_build.x, snapped_build.y)), "zoomed-out build order moves to a valid spot beside the cursor")
	view.camera_distance = 420.0
	view.target_camera_distance = 420.0
	check(view._resolve_build_target(100, pad_edge) == Vector2.INF, "close build order is refused rather than moved")
	check(view.fuel_depot_state.size() == 6, "the theater holds civilian and enemy fuel depots")
	for depot in view.fuel_depot_state.values():
		check(absf(HeightMap.presentation_land_mask(depot.position.x, view.terrain_world_width, depot.position.y) - 1.0) < 0.001, "fuel depot %d stands inland" % int(depot.id))
	var civilian_depot: Dictionary = view.fuel_depot_state[910]
	var enemy_depot: Dictionary = view.fuel_depot_state[920]
	check(int(civilian_depot.owner) == -1 and int(enemy_depot.owner) == 1, "civilian depots start unclaimed and enemy depots start enemy-held")
	view.extension.call("update_simulation", 50.0)
	view._update_hud()
	check(is_equal_approx(float(enemy_depot.stock), 4000.0), "an enemy depot holds its stock until captured")
	var fuel_before_capture := float(view.extension.call("economy_get_tactical_resources", commander_id)[2])
	# Inside the tank's 150 m view range but well outside the 40 m capture radius.
	var capture_spawn: Vector2 = civilian_depot.position + Vector2(120.0, 0.0)
	var capture_unit: int = view.extension.call("create_unit_with_type", capture_spawn.x, capture_spawn.y, 0, 0)
	check(capture_unit > 0, "depot capture fixture is created")
	view._register_presented_unit(capture_unit, 0, 0, capture_spawn)
	# Fog of war: the player can only order a capture on a depot it has seen,
	# so the fixture unit spots it first. Sight is recomputed every few ticks.
	for _sight_tick in range(40):
		view.extension.call("update_simulation", 50.0)
		view._refresh_site_intel()
		if bool(civilian_depot.discovered):
			break
	check(bool(civilian_depot.discovered), "the capture unit spots the civilian depot before it is ordered there")
	view._clear_selection()
	view._set_selected(capture_unit, true)
	aim_camera_at(view, civilian_depot.position)
	view._set_material_order_mode(1)
	view._issue_material_site_order(view.camera.unproject_position(terrain_point(view, civilian_depot.position)))
	view.extension.call("update_simulation", 50.0)
	view._update_hud()
	check(int(civilian_depot.owner) == -1 and bool(civilian_depot.capturing), "a capture order alone does not take a distant depot")
	check(is_equal_approx(float(civilian_depot.stock), 1500.0), "a depot gives no fuel before a unit reaches it")
	for _tick in range(4000):
		view.extension.call("update_simulation", 50.0)
		if _tick % 20 == 0:
			view._sync_fuel_supply()
			if int(civilian_depot.owner) == 0:
				break
	check(int(civilian_depot.owner) == 0, "a unit reaching a civilian depot captures it")
	# Ground vehicles burn fuel driving, so the hand-over is measured while
	# every player vehicle stands still.
	var stopped := 0
	for unit_id in view.player_entity_ids:
		stopped += int(view.extension.call("issue_stop_commands", PackedInt32Array([unit_id]), 0))
	check(stopped >= 2, "the player's vehicles are halted for the measurement")
	for _tick in range(20):
		view.extension.call("update_simulation", 50.0)
	view._update_hud()
	var parked_fuel := float(view.extension.call("economy_get_tactical_resources", commander_id)[2])
	var parked_stock := float(civilian_depot.stock)
	for _tick in range(40):
		view.extension.call("update_simulation", 50.0)
	view._update_hud()
	check(float(civilian_depot.stock) < parked_stock, "a captured depot hands over its stock")
	var fuel_after_capture := float(view.extension.call("economy_get_tactical_resources", commander_id)[2])
	check(fuel_after_capture > parked_fuel, "captured stock reaches the fuel store")
	check(is_equal_approx(fuel_after_capture - parked_fuel, parked_stock - float(civilian_depot.stock)), "captured fuel equals the stock the depot lost")
	check(fuel_before_capture - (parked_fuel - (1500.0 - parked_stock)) > 0.0, "and the tank's drive to the depot burned fuel")
	check(view.resource_sites.get_node_or_null("FuelDepot_910") != null, "the captured depot is visible")
	check(not bool(enemy_depot.discovered) and view.resource_sites.get_node_or_null("FuelDepot_920") == null, "an enemy depot stays off the map until it is found")
	var recon_materials_before := float(view.extension.call("economy_get_tactical_resources", commander_id)[0])
	view._begin_recon_targeting()
	check(view.recon_targeting and view.fuel_supply_status.contains("RECON TARGET"), "plotting a recon flight waits for a map point")
	view._cancel_tactical_modes()
	check(not view.recon_targeting, "a recon flight can be called off before it is plotted")
	view._begin_recon_targeting()
	var unwatched_target := Vector2(-15000.0, 9000.0)
	check(view._order_recon_flight(unwatched_target) and view.fuel_supply_status.contains("RECON FLIGHT INBOUND") and not view.recon_targeting, "a recon flight is plotted straight to a point on the map")
	check(float(view.extension.call("economy_get_tactical_resources", commander_id)[0]) < recon_materials_before, "a recon plane is paid for in Materials")
	var materials_before_shipment := float(view.extension.call("economy_get_tactical_resources", commander_id)[0])
	var fuel_before_shipment := float(view.extension.call("economy_get_tactical_resources", commander_id)[2])
	var shipment_supply: Dictionary = view.extension.call("fuel_supply_state", 0)
	var shipment_accepted: bool = view._request_fuel_shipment()
	view.extension.call("update_simulation", 50.0)  # an order is a command: the next tick applies it
	view._sync_fuel_supply()
	check(shipment_accepted and view.fuel_supply_status.contains("INBOUND"), "a friendly airfield accepts a fuel shipment and the player sees it inbound")
	var stores_after_order: Array = view.extension.call("economy_get_tactical_resources", commander_id)
	# One tick has passed since the order, so ongoing production spending (under 1 Material per tick here) is in the figure too.
	check(absf(float(stores_after_order[0]) - (materials_before_shipment - float(shipment_supply.shipment_material_cost))) < 5.0, "a fuel shipment is paid for in Materials")
	check(float(stores_after_order[2]) < fuel_before_shipment + 100.0, "shipped fuel is not there when ordered")
	check(not view._request_fuel_shipment(), "only one fuel shipment flies at a time")
	var in_flight: Dictionary = view.extension.call("fuel_supply_state", 0)
	var cargo := int(in_flight.get("shipment_transport", -1))
	var cargo_start: PackedFloat32Array = view.extension.call("get_unit_position", cargo)
	check(cargo > 0 and cargo_start.size() >= 2 and cargo_start[0] < float(in_flight.shipment_x) - 1000.0, "a cargo aircraft carries it in from the west")
	# Hold the player's vehicles so their driving burns none of the delivered fuel.
	for unit_id in view.player_entity_ids:
		view.extension.call("issue_stop_commands", PackedInt32Array([unit_id]), 0)
	fuel_before_shipment = float(view.extension.call("economy_get_tactical_resources", commander_id)[2])
	for _tick in range(int(float(in_flight.shipment_duration_ms) / 50.0) + 200):
		view.extension.call("update_simulation", 50.0)
		if not view.extension.call("fuel_supply_state", 0).has("shipment_remaining_ms"):
			break
	view._sync_fuel_supply()
	var stores_after_flight: Array = view.extension.call("economy_get_tactical_resources", commander_id)
	check(float(stores_after_flight[2]) >= fuel_before_shipment + float(shipment_supply.shipment_load), "shipped fuel arrives at the airfield")
	check(view.fuel_supply_status.contains("DELIVERED"), "the player is told the shipment arrived")
	view.camera_distance = 700.0
	view.target_camera_distance = 700.0
	view.camera_target = view._entity_world_position(view.player_entity_ids[0])
	view._update_camera(1.0)
	view._sync_unit_transforms()
	check(view.strategic_icon_overlay.match_view == view and not first_model.model_drawn_by(view.camera) and not first_model.get_node("StrategicZoomVisual").visible, "strategic view uses the screen-space marker overlay instead of a 3D gray dot")
	var zoom_cursor: Vector2 = view.get_viewport().get_visible_rect().size * Vector2(0.82, 0.22)
	var zoom_anchor: Vector2 = view._screen_to_world(zoom_cursor)
	var centre_anchor: Vector2 = view._screen_to_world(view.get_viewport().get_visible_rect().get_center())
	check(zoom_anchor.distance_to(centre_anchor) > 100.0 and zoom_anchor.distance_to(centre_anchor) < 5000.0, "cursor-zoom regression fixture uses nearby terrain materially away from screen centre")
	var wheel_zoom := InputEventMouseButton.new()
	wheel_zoom.button_index = MOUSE_BUTTON_WHEEL_UP
	wheel_zoom.pressed = true
	wheel_zoom.position = zoom_cursor
	view._unhandled_input(wheel_zoom)
	for frame in range(75):
		view._update_camera(1.0 / 60.0)
	var zoom_after: Vector2 = view._screen_to_world(zoom_cursor)
	check(zoom_after.distance_to(zoom_anchor) <= 25.0 and not view.zoom_focus_pending, "strategic zoom keeps the terrain under the cursor within the validated 25 m tolerance")
	view.target_camera_distance = 24.0
	view._update_camera(1.0)
	check(view.camera.global_position.y >= view._terrain_height_at(view.camera.global_position.x, view.camera.global_position.z) + 5.9, "close camera stays above the terrain clearance floor")
	print("GODOT_SKIRMISH_PRESENTATION checks=%d failures=%d" % [checks, failures])
	view.queue_free()
	await process_frame
	# The audio server lets go of a stopped sound on its own thread, on its own
	# clock; quitting sooner reports it as still in use.
	await create_timer(0.2).timeout
	quit(1 if failures > 0 else 0)
