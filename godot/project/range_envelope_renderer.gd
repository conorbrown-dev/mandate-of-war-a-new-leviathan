class_name RangeEnvelopeRenderer
extends Node3D
## Draws ground units' range circles as one merged outline per side and range
## kind, the way Forged Alliance merges overlapping range rings: an arc is
## drawn only where it is not inside another circle of the same kind and side,
## so a group shows its combined reach instead of a tangle of rings. Lines are
## the same curved, terrain-following, 3 px outline the fog of war edge uses.
## Presentation only; the ranges come from the simulation's unit profiles.

const RangeOutlineScript := preload("res://range_outline.gd")
const KIND_COLORS := {
	"VisibilityHex": Color("#2d8cff"),
	"RadarHex": Color("#a04dff"),
	"AttackHex": Color("#e33b3b"),
}
const LINE_LIFT := 0.12
# Coincident circles (two the same size and place) are not "inside" each
# other, so both are kept; a shared arc simply draws once over the other.
const INSIDE_MARGIN := 0.01

var _views := {}
var _signatures := {}
var _next_key := 0
# A moving group's outline is redrawn at most this often; a new one at once.
const REDRAW_INTERVAL_MSEC := 100
var _last_redraw_msec := -REDRAW_INTERVAL_MSEC
var rebuild_count := 0
# Circle pairs compared by the last merged_outline, for contracts.
static var coverage_tests := 0


## hexes_by_key: "faction:kind" -> Array of {center: Vector2, radius: float,
## dash_phase: int}. height_at(x, z) drapes the lines over the ground.
## At most one changed outline is rebuilt per call, so a large moving army
## spreads the work over frames instead of stalling one.
func update_envelopes(hexes_by_key: Dictionary, height_at: Callable) -> void:
	for key in _views.keys():
		if not hexes_by_key.has(key):
			(_views[key] as MeshInstance3D).queue_free()
			_views.erase(key)
			_signatures.erase(key)
	var keys := hexes_by_key.keys()
	keys.sort()
	for offset in range(keys.size()):
		var key: String = keys[(_next_key + offset) % keys.size()]
		var signature := _signature_of(hexes_by_key[key])
		if _signatures.has(key) and _signatures[key] == signature:
			continue
		var fresh := not _signatures.has(key)
		if not fresh and Time.get_ticks_msec() - _last_redraw_msec < REDRAW_INTERVAL_MSEC:
			continue
		if not fresh:
			_last_redraw_msec = Time.get_ticks_msec()
		_signatures[key] = signature
		_next_key = (_next_key + offset + 1) % keys.size()
		rebuild_count += 1
		_rebuild(key, hexes_by_key[key], height_at)
		return


func _rebuild(key: String, hexes: Array, height_at: Callable) -> void:
	var kind := String(key).get_slice(":", 1)
	var view: MeshInstance3D = _views.get(key)
	if view == null:
		view = MeshInstance3D.new()
		view.name = "Envelope_%s" % String(key).replace(":", "_")
		view.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
		view.material_override = _material_for(kind)
		add_child(view)
		_views[key] = view
	var points := PackedVector3Array()
	for point in merged_outline(hexes):
		var height: float = height_at.call(point.x, point.y) if height_at.is_valid() else 0.0
		points.append(Vector3(point.x, height + LINE_LIFT, point.y))
	view.mesh = RangeOutlineScript.ribbon_mesh(points)


## The merged outline as line-segment endpoint pairs. Each circle is split into
## the same short pieces a single unit's circle uses, so the result follows the
## terrain and keeps the dashes that tell coincident sight and weapon ranges apart.
## The geometry is in src/bridge/range_outline.hpp: in script it stalled a frame.
static func merged_outline(hexes: Array) -> PackedVector2Array:
	var centers := PackedVector2Array()
	var radii := PackedFloat32Array()
	var pieces := PackedInt32Array()
	var dash_phases := PackedInt32Array()
	for hex in hexes:
		var radius := float(hex.radius)
		var dash_phase := int(hex.get("dash_phase", -1))
		centers.append(hex.center as Vector2)
		radii.append(radius)
		pieces.append(RangeOutlineScript.piece_count(radius, dash_phase >= 0))
		dash_phases.append(dash_phase)
	var outline: Dictionary = RtsExtension.merged_range_outline(centers, radii, pieces, dash_phases)
	coverage_tests = outline.tests
	return outline.points


static func inside_hex(point: Vector2, hex: Dictionary) -> bool:
	return point.distance_to(hex.center as Vector2) < float(hex.radius) - INSIDE_MARGIN


func _material_for(kind: String) -> ShaderMaterial:
	return RangeOutlineScript.material_for(KIND_COLORS.get(kind, Color.WHITE))


# Centres to the nearest half metre: small drift does not redraw the outline.
static func _signature_of(hexes: Array) -> PackedInt32Array:
	var parts := PackedInt32Array()
	parts.resize(hexes.size() * 4)
	var at := 0
	for hex in hexes:
		var center: Vector2 = hex.center
		parts[at] = roundi(center.x * 2.0)
		parts[at + 1] = roundi(center.y * 2.0)
		parts[at + 2] = roundi(float(hex.radius) * 10.0)
		parts[at + 3] = int(hex.get("dash_phase", -1))
		at += 4
	return parts
