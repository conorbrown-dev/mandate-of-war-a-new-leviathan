extends RefCounted
## Presentation preferences for how much the picture costs. Nothing here reaches
## the simulation: a match plays the same at every setting.

const SETTINGS_PATH := "user://graphics.cfg"
## Metres of camera distance below which units cast shadows; 0 turns them off.
## Past 600 m the models are not drawn, so a larger value would change nothing.
const UNIT_SHADOW_DISTANCES := [0.0, 100.0, 200.0, 300.0, 400.0, 500.0, 600.0]
const DEFAULT_UNIT_SHADOW_DISTANCE := 600.0

var unit_shadow_distance := DEFAULT_UNIT_SHADOW_DISTANCE
## Range outlines for every unit of the player; off, only for selected ones.
var show_all_ranges := false
# Where it is kept; a test points it elsewhere.
var path := SETTINGS_PATH


func load_saved() -> void:
	var config := ConfigFile.new()
	if config.load(path) != OK:
		return
	var stored: Variant = config.get_value("shadows", "unit_distance", DEFAULT_UNIT_SHADOW_DISTANCE)
	if typeof(stored) in [TYPE_FLOAT, TYPE_INT] and is_finite(float(stored)):
		unit_shadow_distance = nearest_unit_shadow_distance(float(stored))
	var ranges: Variant = config.get_value("overlays", "all_unit_ranges", false)
	if typeof(ranges) == TYPE_BOOL:
		show_all_ranges = ranges


func save() -> Error:
	var config := ConfigFile.new()
	config.load(path)
	config.set_value("shadows", "unit_distance", unit_shadow_distance)
	config.set_value("overlays", "all_unit_ranges", show_all_ranges)
	return config.save(path)


func set_unit_shadow_distance(metres: float) -> void:
	if is_finite(metres):
		unit_shadow_distance = nearest_unit_shadow_distance(metres)


## Whether units cast shadows with the camera this far out.
func units_cast_shadows_at(camera_distance: float) -> bool:
	return unit_shadow_distance > 0.0 and camera_distance < unit_shadow_distance


static func nearest_unit_shadow_distance(metres: float) -> float:
	var nearest: float = UNIT_SHADOW_DISTANCES[0]
	for option: float in UNIT_SHADOW_DISTANCES:
		if absf(option - metres) < absf(nearest - metres):
			nearest = option
	return nearest


static func label_for(metres: float) -> String:
	if metres <= 0.0:
		return "OFF"
	return "%d m%s" % [int(metres), "  (DEFAULT)" if is_equal_approx(metres, DEFAULT_UNIT_SHADOW_DISTANCE) else ""]
