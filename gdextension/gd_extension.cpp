#include <algorithm>
#include <cstring>
#include <span>
#include <cstdint>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <optional>
#include <unordered_set>
#include <vector>
#include <limits>

#include <godot_cpp/classes/os.hpp>
#include <godot_cpp/classes/project_settings.hpp>
#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/godot.hpp>
#include <godot_cpp/variant/packed_float32_array.hpp>
#include <godot_cpp/variant/packed_int32_array.hpp>
#include <godot_cpp/variant/packed_string_array.hpp>
#include <godot_cpp/variant/packed_vector2_array.hpp>
#include <godot_cpp/variant/vector2.hpp>
#include <godot_cpp/variant/string.hpp>
#include <godot_cpp/variant/dictionary.hpp>

#include "production/production.hpp"
#include "territory/installations.hpp"
#include "map/map_loader.hpp"
#include "mow/sim/ticks.hpp"
#include "ecs/components/factions.hpp"
#include "content/file_host_io.hpp"
#include "content/scenario_loader.hpp"
#include "bridge/arguments.hpp"
#include "bridge/debug_access.hpp"
#include "bridge/debug_mode.hpp"
#include "bridge/orders.hpp"
#include "bridge/range_outline.hpp"
#include "bridge/session.hpp"
#include "edge/numbers.hpp"
#include <bit>
#include "content/skirmish.hpp"
#include "util/host_io.hpp"
#include "simulation/world_setup.hpp"
#include "stats/stats_manager.hpp"

using namespace godot;

namespace {
// The simulation's tick, for the figures the HUD shows in seconds.
constexpr int kTicksPerSecond = static_cast<int>(mow::sim::kTicksPerSecond);
constexpr float kTickSeconds = 1.0f / static_cast<float>(mow::sim::kTicksPerSecond);
static_assert(kTickSeconds == 0.05f, "the HUD's second counts are as they were");
// The one bridge session of the one simulation: its frame clock and snapshots are session
// pacing and presentation data, not match state. A new match resets it (start_simulation,
// reset_simulation, skirmish_load, scenario_start).
rts::bridge::Session& session() {
    static rts::bridge::Session instance(*rts::runtime_simulation());
    return instance;
}
rts::bridge::FrameClock& frame_clock() { return session().clock(); }

// Whether this run asked for the DEBUG methods (bridge/debug_mode.hpp). Set once, at start-up.
bool debug_bridge = false;

bool read_debug_request() {
    OS* os = OS::get_singleton();
    const auto text = [](const String& value) { return std::string(value.utf8().get_data()); };
    const auto list = [&text](const PackedStringArray& values) {
        std::vector<std::string> out;
        for (int64_t index = 0; index < values.size(); ++index) out.push_back(text(values[index]));
        return out;
    };
    return rts::bridge::debug_bridge_requested(list(os->get_cmdline_args()), list(os->get_cmdline_user_args()),
        [os, &text](const char* name) { return text(os->get_environment(name)); });
}

// The first line of every DEBUG method: in a normal run it changes nothing and says so.
bool debug_allowed(const char* method) {
    if (session().networked()) {
        ERR_PRINT(String("RtsExtension.") + method + " is a debug method: it changes this machine's world alone, "
                  "so it is refused during a network match");
        return false;
    }
    if (!debug_bridge) {
        ERR_PRINT(String("RtsExtension.") + method + " is a debug method and this run did not ask for them: "
                  "start with MANDATE_DEBUG_BRIDGE=1 (see src/bridge/debug_mode.hpp)");
    }
    return debug_bridge;
}

PackedFloat32Array to_packed(const std::vector<float>& values) {
    PackedFloat32Array packed;
    packed.resize(static_cast<int64_t>(values.size()));
    if (!values.empty()) std::memcpy(packed.ptrw(), values.data(), values.size() * sizeof(float));
    return packed;
}
PackedByteArray to_packed(const std::vector<uint8_t>& values) {
    PackedByteArray packed;
    packed.resize(static_cast<int64_t>(values.size()));
    if (!values.empty()) std::memcpy(packed.ptrw(), values.data(), values.size());
    return packed;
}
PackedInt32Array to_packed(const std::vector<int32_t>& values) {
    PackedInt32Array packed;
    packed.resize(static_cast<int64_t>(values.size()));
    if (!values.empty()) std::memcpy(packed.ptrw(), values.data(), values.size() * sizeof(int32_t));
    return packed;
}
std::span<const int32_t> ids_of(const PackedInt32Array& values) {
    return {values.ptr(), static_cast<size_t>(values.size())};
}
PackedVector2Array to_vector2s(const rts::bridge::Points& points) {
    PackedVector2Array packed;
    packed.resize(static_cast<int64_t>(points.size()));
    for (size_t index = 0; index < points.size(); ++index) {
        packed.set(static_cast<int64_t>(index),
                   Vector2(rts::edge::to_float(points[index].first), rts::edge::to_float(points[index].second)));
    }
    return packed;
}
// How much of a build job is done, from 0 to 1, for the progress bar.
float build_fraction(const rts::ConstructionQueueEntry& job) {
    return job.total_ticks == 0 ? 0.0f : static_cast<float>(job.done_ticks) / static_cast<float>(job.total_ticks);
}
}  // namespace

class RtsExtension final : public RefCounted {
    GDCLASS(RtsExtension, RefCounted);

protected:
    static void _bind_methods() {
        ClassDB::bind_method(D_METHOD("skirmish_save_replay", "path"), &RtsExtension::skirmish_save_replay);
        ClassDB::bind_method(D_METHOD("skirmish_verify_replay", "path"), &RtsExtension::skirmish_verify_replay);
        ClassDB::bind_method(D_METHOD("skirmish_load", "path"), &RtsExtension::skirmish_load);
        ClassDB::bind_method(D_METHOD("skirmish_update", "delta_ms"), &RtsExtension::skirmish_update);
        ClassDB::bind_method(D_METHOD("skirmish_state"), &RtsExtension::skirmish_state);
        ClassDB::bind_method(D_METHOD("skirmish_stats_summary"), &RtsExtension::skirmish_stats_summary);
        ClassDB::bind_method(D_METHOD("skirmish_command", "type", "ids", "x", "y", "extra"), &RtsExtension::skirmish_command);
        ClassDB::bind_method(D_METHOD("start_simulation"), &RtsExtension::start_simulation);
        ClassDB::bind_method(D_METHOD("stop_simulation"), &RtsExtension::stop_simulation);
        ClassDB::bind_method(D_METHOD("reset_simulation"), &RtsExtension::reset_simulation);
        ClassDB::bind_method(D_METHOD("configure_world_size", "width", "height"), &RtsExtension::configure_world_size);
        ClassDB::bind_method(D_METHOD("get_structure_site", "structure_type", "x", "y"), &RtsExtension::get_structure_site);
        ClassDB::bind_method(D_METHOD("get_active_earthworks"), &RtsExtension::get_active_earthworks);
        ClassDB::bind_method(D_METHOD("get_terrain_revision"), &RtsExtension::get_terrain_revision);
        ClassDB::bind_method(D_METHOD("get_terrain_heights"), &RtsExtension::get_terrain_heights);
        ClassDB::bind_method(D_METHOD("skirmish_set_ai_enabled", "enabled"), &RtsExtension::skirmish_set_ai_enabled);
        ClassDB::bind_static_method("RtsExtension", D_METHOD("merged_range_outline", "centers", "radii", "pieces", "dash_phases"),
                                    &RtsExtension::merged_range_outline);
        ClassDB::bind_method(D_METHOD("is_land_position", "x", "y"), &RtsExtension::is_land_position);
        ClassDB::bind_method(D_METHOD("block_civilian_area", "x", "y", "radius"), &RtsExtension::block_civilian_area);
        ClassDB::bind_method(D_METHOD("validate_structure_placement", "structure_type", "x", "y"), &RtsExtension::validate_structure_placement);
        ClassDB::bind_method(D_METHOD("resolve_structure_site", "engineer_id", "structure_type", "x", "y", "tolerance"), &RtsExtension::resolve_structure_site);
        ClassDB::bind_method(D_METHOD("validate_engineer_placement", "x", "y"), &RtsExtension::validate_engineer_placement);
        ClassDB::bind_method(D_METHOD("validate_road_placement", "start_x", "start_y", "end_x", "end_y"), &RtsExtension::validate_road_placement);
        ClassDB::bind_method(D_METHOD("queue_road", "engineer_id", "faction_id", "start_x", "start_y", "end_x", "end_y"), &RtsExtension::queue_road);
        ClassDB::bind_method(D_METHOD("get_road_segments"), &RtsExtension::get_road_segments);
        ClassDB::bind_method(D_METHOD("update_simulation", "delta_ms"), &RtsExtension::update_simulation);
        ClassDB::bind_method(D_METHOD("create_unit", "x", "y"), &RtsExtension::create_unit);
        ClassDB::bind_method(D_METHOD("create_faction_base", "faction_id", "x", "y"), &RtsExtension::create_faction_base);
        ClassDB::bind_method(D_METHOD("destroy_resource_site", "entity_id", "x", "y"), &RtsExtension::destroy_resource_site);
        ClassDB::bind_method(D_METHOD("destroy_unit", "entity_id"), &RtsExtension::destroy_unit);
        ClassDB::bind_method(D_METHOD("get_entity_ids"), &RtsExtension::get_entity_ids);
        ClassDB::bind_method(D_METHOD("get_unpresented_entities", "known_entity_ids"), &RtsExtension::get_unpresented_entities);
        ClassDB::bind_method(
            D_METHOD("move_units_formation", "entity_ids", "center_x", "center_y", "spacing"),
            &RtsExtension::move_units_formation
        );
        // queued=true appends a waypoint (Shift + right click) instead of
        // replacing each unit's move order.
        ClassDB::bind_method(
            D_METHOD("issue_move_commands", "entity_ids", "player_id", "center_x", "center_y", "spacing", "queued"),
            &RtsExtension::issue_move_commands,
            DEFVAL(false)
        );
        ClassDB::bind_method(
            D_METHOD("issue_stop_commands", "entity_ids", "player_id"),
            &RtsExtension::issue_stop_commands
        );
        ClassDB::bind_method(
            D_METHOD("issue_attack_commands", "entity_ids", "player_id", "target_entity_id"),
            &RtsExtension::issue_attack_commands
        );
        ClassDB::bind_method(
            D_METHOD("issue_build_commands", "entity_ids", "player_id", "x", "y", "unit_type"),
            &RtsExtension::issue_build_commands
        );
        ClassDB::bind_method(
            D_METHOD("issue_harvest_commands", "entity_ids", "player_id", "x", "y"),
            &RtsExtension::issue_harvest_commands
        );
        ClassDB::bind_method(
            D_METHOD("issue_install_commands", "entity_ids", "player_id", "x", "y", "installation_type"),
            &RtsExtension::issue_install_commands
        );
        ClassDB::bind_method(D_METHOD("get_entity_count"), &RtsExtension::get_entity_count);
        ClassDB::bind_method(D_METHOD("get_unit_position", "entity_id"), &RtsExtension::get_unit_position);
        ClassDB::bind_method(D_METHOD("has_unit_move_target", "entity_id"), &RtsExtension::has_unit_move_target);
        ClassDB::bind_method(D_METHOD("get_unit_routes", "entity_ids", "player_id"), &RtsExtension::get_unit_routes);
        ClassDB::bind_method(D_METHOD("get_unit_waypoints", "entity_ids", "player_id"), &RtsExtension::get_unit_waypoints);
        ClassDB::bind_method(D_METHOD("get_whole_groups", "entity_ids", "player_id"), &RtsExtension::get_whole_groups);
        ClassDB::bind_method(D_METHOD("get_unit_transforms", "entity_ids"), &RtsExtension::get_unit_transforms);
        ClassDB::bind_method(D_METHOD("get_unit_steering_state", "entity_id"), &RtsExtension::get_unit_steering_state);
        ClassDB::bind_method(D_METHOD("create_unit_with_type", "x", "y", "unit_type", "faction_id"), &RtsExtension::create_unit_with_type);
        ClassDB::bind_method(D_METHOD("get_unit_visual_id", "unit_type"), &RtsExtension::get_unit_visual_id);
        ClassDB::bind_method(D_METHOD("get_unit_display_name", "entity_id"), &RtsExtension::get_unit_display_name);
        ClassDB::bind_method(D_METHOD("set_expected_visual_pack", "pack_id", "pack_version", "sha256"), &RtsExtension::set_expected_visual_pack);
        ClassDB::bind_method(D_METHOD("economy_get_resource_node_count"), &RtsExtension::economy_get_resource_node_count);
        ClassDB::bind_method(D_METHOD("economy_get_tactical_resources", "storage_id"), &RtsExtension::economy_get_tactical_resources);
        ClassDB::bind_method(D_METHOD("territory_get_zone_count"), &RtsExtension::territory_get_zone_count);
        ClassDB::bind_method(D_METHOD("territory_get_zone_info", "zone_id"), &RtsExtension::territory_get_zone_info);
        ClassDB::bind_method(D_METHOD("territory_get_installation_info", "x", "y"), &RtsExtension::territory_get_installation_info);
        ClassDB::bind_method(D_METHOD("control_point_battle_begin", "points", "player_faction", "enemy_faction", "hold_duration_ms"), &RtsExtension::control_point_battle_begin);
        ClassDB::bind_method(D_METHOD("control_point_battle_state"), &RtsExtension::control_point_battle_state);
        ClassDB::bind_method(D_METHOD("reinforcement_delivery_select_zone", "faction_id", "x", "y"), &RtsExtension::reinforcement_delivery_select_zone);
        ClassDB::bind_method(D_METHOD("reinforcement_delivery_request", "faction_id"), &RtsExtension::reinforcement_delivery_request);
        ClassDB::bind_method(D_METHOD("reinforcement_delivery_set_resources", "faction_id", "material", "energy"), &RtsExtension::reinforcement_delivery_set_resources);
        ClassDB::bind_method(D_METHOD("reinforcement_delivery_state"), &RtsExtension::reinforcement_delivery_state);
        ClassDB::bind_method(D_METHOD("match_configure_key_sites", "site_ids", "required", "hold_seconds"), &RtsExtension::match_configure_key_sites);
        ClassDB::bind_method(D_METHOD("match_state"), &RtsExtension::match_state);
        ClassDB::bind_method(D_METHOD("ai_styles"), &RtsExtension::ai_styles);
        ClassDB::bind_method(D_METHOD("ai_style"), &RtsExtension::ai_style);
        ClassDB::bind_method(D_METHOD("match_record_set_info", "key", "value"), &RtsExtension::match_record_set_info);
        ClassDB::bind_method(D_METHOD("match_record_state"), &RtsExtension::match_record_state);
        ClassDB::bind_method(D_METHOD("match_record_json"), &RtsExtension::match_record_json);
        ClassDB::bind_method(D_METHOD("vision_state", "faction_id"), &RtsExtension::vision_state);
        ClassDB::bind_method(D_METHOD("vision_revision"), &RtsExtension::vision_revision);
        ClassDB::bind_method(D_METHOD("can_see", "faction_id", "x", "y", "airborne"), &RtsExtension::can_see, DEFVAL(false));
        ClassDB::bind_method(D_METHOD("get_combat_events", "after_sequence", "faction_id"), &RtsExtension::get_combat_events);
        ClassDB::bind_method(D_METHOD("get_radio_events", "after_sequence", "faction_id"), &RtsExtension::get_radio_events);
        ClassDB::bind_method(D_METHOD("get_removed_entities", "entity_ids"), &RtsExtension::get_removed_entities);
        ClassDB::bind_method(D_METHOD("get_airborne_flags", "entity_ids"), &RtsExtension::get_airborne_flags);
        ClassDB::bind_method(D_METHOD("get_unit_range_profile", "entity_id"), &RtsExtension::get_unit_range_profile);
        ClassDB::bind_method(D_METHOD("get_aircraft_approach_poses", "entity_ids"), &RtsExtension::get_aircraft_approach_poses);
        ClassDB::bind_method(D_METHOD("transport_route", "faction_id", "mode"), &RtsExtension::transport_route);
        ClassDB::bind_method(D_METHOD("order_ground_transport", "faction_id", "unit_type", "mode"), &RtsExtension::order_ground_transport);
        ClassDB::bind_method(D_METHOD("order_naval_unit", "faction_id", "unit_type"), &RtsExtension::order_naval_unit);
        ClassDB::bind_method(D_METHOD("port_attack_target", "faction_id", "x", "y"), &RtsExtension::port_attack_target);
        ClassDB::bind_method(D_METHOD("ports_state"), &RtsExtension::ports_state);
        ClassDB::bind_method(D_METHOD("landing_zone_set", "faction_id", "x", "y"), &RtsExtension::landing_zone_set);
        ClassDB::bind_method(D_METHOD("delivery_state", "faction_id"), &RtsExtension::delivery_state);
        ClassDB::bind_method(D_METHOD("material_sites_state", "player_id"), &RtsExtension::material_sites_state);
        ClassDB::bind_method(D_METHOD("enemy_airfields_in_sight", "player_id"), &RtsExtension::enemy_airfields_in_sight);
        ClassDB::bind_method(D_METHOD("paradrop_refusal", "faction_id", "unit_type", "x", "y", "count"), &RtsExtension::paradrop_refusal, DEFVAL(1));
        ClassDB::bind_method(D_METHOD("order_paradrop", "faction_id", "unit_type", "x", "y", "count"), &RtsExtension::order_paradrop, DEFVAL(1));
        ClassDB::bind_method(D_METHOD("submit_command", "player_id", "type", "ids", "x", "y", "extra"), &RtsExtension::submit_command);
        ClassDB::bind_method(D_METHOD("advance", "real_seconds"), &RtsExtension::advance);
        ClassDB::bind_method(D_METHOD("presentation_poses", "entity_ids"), &RtsExtension::presentation_poses);
        ClassDB::bind_method(D_METHOD("new_entities"), &RtsExtension::new_entities);
        ClassDB::bind_method(D_METHOD("removed_entities"), &RtsExtension::removed_entities);
        ClassDB::bind_method(D_METHOD("get_tick_clock"), &RtsExtension::get_tick_clock);
        ClassDB::bind_method(D_METHOD("set_game_speed", "scale"), &RtsExtension::set_game_speed);
        ClassDB::bind_method(D_METHOD("get_game_speed"), &RtsExtension::get_game_speed);
        ClassDB::bind_method(D_METHOD("is_multiplayer_session"), &RtsExtension::is_multiplayer_session);
        ClassDB::bind_method(D_METHOD("net_host", "address", "port", "input_delay_ticks"), &RtsExtension::net_host, DEFVAL(3));
        ClassDB::bind_method(D_METHOD("net_join", "host", "port", "input_delay_ticks"), &RtsExtension::net_join, DEFVAL(3));
        ClassDB::bind_method(D_METHOD("net_leave"), &RtsExtension::net_leave);
        ClassDB::bind_method(D_METHOD("net_status"), &RtsExtension::net_status);
        ClassDB::bind_method(D_METHOD("lobby_host", "address", "port", "name", "map_size_km", "input_delay_ticks"), &RtsExtension::lobby_host);
        ClassDB::bind_method(D_METHOD("lobby_join", "host", "port", "name"), &RtsExtension::lobby_join);
        ClassDB::bind_method(D_METHOD("lobby_update", "delta_seconds"), &RtsExtension::lobby_update);
        ClassDB::bind_method(D_METHOD("lobby_status"), &RtsExtension::lobby_status);
        ClassDB::bind_method(D_METHOD("lobby_set_settings", "map_size_km", "input_delay_ticks"), &RtsExtension::lobby_set_settings);
        ClassDB::bind_method(D_METHOD("lobby_set_ready", "ready"), &RtsExtension::lobby_set_ready);
        ClassDB::bind_method(D_METHOD("lobby_start"), &RtsExtension::lobby_start);
        ClassDB::bind_method(D_METHOD("lobby_leave"), &RtsExtension::lobby_leave);
        ClassDB::bind_method(D_METHOD("net_start_from_lobby"), &RtsExtension::net_start_from_lobby);
        ClassDB::bind_method(D_METHOD("state_hash"), &RtsExtension::state_hash);
        ClassDB::bind_method(D_METHOD("fuel_shipment_request", "faction_id", "by_sea"), &RtsExtension::fuel_shipment_request, DEFVAL(false));
        ClassDB::bind_method(D_METHOD("fuel_supply_state", "faction_id"), &RtsExtension::fuel_supply_state);
        ClassDB::bind_method(D_METHOD("economy_assign_fuel_depot", "depot_id", "faction_id"), &RtsExtension::economy_assign_fuel_depot);
        ClassDB::bind_method(D_METHOD("power_grid_state", "faction_id"), &RtsExtension::power_grid_state);
        ClassDB::bind_method(D_METHOD("power_order", "entity_id", "faction_id", "order", "target"), &RtsExtension::power_order);
        ClassDB::bind_method(D_METHOD("economy_assign_material_site", "site_id", "faction_id"), &RtsExtension::economy_assign_material_site);
        ClassDB::bind_method(D_METHOD("get_build_catalog", "faction_id"), &RtsExtension::get_build_catalog);
        ClassDB::bind_method(D_METHOD("queue_faction_structure", "faction_id", "structure_type", "x", "y"), &RtsExtension::queue_faction_structure);
        ClassDB::bind_method(D_METHOD("scenario_start", "scenario_id", "map_size_km", "ai_assault", "ai_doctrine", "ai_difficulty"), &RtsExtension::scenario_start, DEFVAL(40), DEFVAL(true), DEFVAL(String()), DEFVAL(String()));
        ClassDB::bind_method(D_METHOD("world_manifest"), &RtsExtension::world_manifest);
        ClassDB::bind_method(D_METHOD("queue_faction_unit", "faction_id", "unit_type", "x", "y"), &RtsExtension::queue_faction_unit);
        ClassDB::bind_method(D_METHOD("issue_engineer_build", "engineer_id", "faction_id", "build_type", "x", "y", "queued"), &RtsExtension::issue_engineer_build, DEFVAL(false));
        ClassDB::bind_method(D_METHOD("get_pending_builds", "engineer_id"), &RtsExtension::get_pending_builds);
        ClassDB::bind_method(D_METHOD("get_placed_builds", "after_index"), &RtsExtension::get_placed_builds);
        ClassDB::bind_method(D_METHOD("get_hud_state", "faction_id", "storage_id", "selected_entity_id", "fob_x", "fob_y", "include_fob"), &RtsExtension::get_hud_state);
        ClassDB::bind_method(D_METHOD("get_unit_health", "entity_id"), &RtsExtension::get_unit_health);
        ClassDB::bind_method(D_METHOD("map_loader_load_map", "path"), &RtsExtension::map_loader_load_map);
    }
    
    Array territory_get_zone_info(int64_t zone_id) const {
        const auto& zones = rts::runtime_simulation()->territory().zones;
        const int index = static_cast<int>(zone_id);
        if (index < 0 || index >= static_cast<int>(zones.size())) return Array();
        const auto& zone = zones[static_cast<size_t>(index)];
        Array info;
        info.append(rts::edge::to_float(zone.center_x));
        info.append(rts::edge::to_float(zone.center_y));
        info.append(static_cast<int>(zone.state));
        info.append(static_cast<int>(zone.type));
        info.append(static_cast<int>(zone.security_score.floor_int()));
        return info;
    }

    Array territory_get_installation_info(double x, double y) const {
        const auto at_x = rts::edge::fixed_from(static_cast<float>(x));
        const auto at_y = rts::edge::fixed_from(static_cast<float>(y));
        if (!at_x || !at_y) return Array();
        const auto installation = rts::territory::installation_at(rts::runtime_simulation()->territory(), *at_x, *at_y);
        if (!installation.active && !installation.constructing) return Array();
        Array info;
        info.append(static_cast<int>(installation.type));
        info.append(static_cast<int>(installation.faction));
        info.append(installation.active ? 1 : 0);
        info.append(installation.constructing ? 1 : 0);
        info.append(rts::edge::to_float(installation.construction_progress));
        info.append(rts::edge::to_float(installation.construction_cost));
        return info;
    }

    int territory_get_zone_count() const {
        return static_cast<int>(rts::runtime_simulation()->territory().zones.size());
    }

    bool control_point_battle_begin(const PackedFloat32Array& packed_points, int64_t player_faction,
                                    int64_t enemy_faction, double hold_duration_ms) const {
        if (!debug_allowed("control_point_battle_begin")) return false;
        const float hold_ms = static_cast<float>(hold_duration_ms);
        if (packed_points.is_empty() || packed_points.size() % 3 != 0 ||
            player_faction < 0 || player_faction > 2 || enemy_faction < 0 || enemy_faction > 2 ||
            !std::isfinite(hold_ms) || !(hold_ms > 0.0f)) return false;
        std::vector<rts::ControlPointDefinition> points;
        points.reserve(static_cast<size_t>(packed_points.size() / 3));
        for (int index = 0; index < packed_points.size(); index += 3) {
            const auto x = rts::edge::fixed_from(packed_points[index]);
            const auto y = rts::edge::fixed_from(packed_points[index + 1]);
            const auto radius = rts::edge::fixed_from(packed_points[index + 2]);
            if (!x || !y || !radius) return false;
            points.push_back({*x, *y, *radius});
        }
        return rts::bridge::debug_world(*rts::runtime_simulation()).begin_control_point_battle(
            points, static_cast<rts::FactionId>(player_faction),
            static_cast<rts::FactionId>(enemy_faction), rts::edge::ticks_covering(hold_ms));
    }

    Dictionary control_point_battle_state() const {
        const auto& battle = rts::runtime_simulation()->control_point_battle();
        Dictionary state;
        state["result"] = static_cast<int>(battle.result());
        state["hold_elapsed_ms"] = battle.hold_elapsed_ticks() * static_cast<int>(mow::sim::kTickMilliseconds);
        state["hold_duration_ms"] = battle.hold_duration_ticks() * static_cast<int>(mow::sim::kTickMilliseconds);
        Array points;
        for (const auto& point : battle.points()) {
            Dictionary value;
            value["x"] = rts::edge::to_float(point.definition.x);
            value["y"] = rts::edge::to_float(point.definition.y);
            value["radius"] = rts::edge::to_float(point.definition.radius);
            value["state"] = static_cast<int>(point.state);
            value["capture_progress"] = rts::edge::to_float(point.capture_progress());
            value["friendly_units"] = point.friendly_units;
            value["enemy_units"] = point.enemy_units;
            points.append(value);
        }
        state["points"] = points;
        return state;
    }

    // Orders that change the world are commands: they go in the queue and the next
    // tick applies them. The answer here is whether the order was accepted into
    // the queue (the simulation's read-only refusal says so), and a refused order's
    // reason is kept here for the HUD, since the simulation never ran it.
    bool reinforcement_delivery_select_zone(int64_t faction_id, double x, double y) const {
        if (faction_id < 0 || faction_id > 2) return false;
        auto* simulation = rts::runtime_simulation();
        const auto faction = static_cast<rts::FactionId>(faction_id);
        const std::string refusal = rts::bridge::reinforcement_zone_refusal(*simulation, faction, x, y);
        if (!refusal.empty()) {
            delivery_refusal_ = String(refusal.c_str());
            return false;
        }
        delivery_refusal_ = String();
        return rts::bridge::select_reinforcement_zone(*simulation, faction, x, y);
    }

    bool reinforcement_delivery_request(int64_t faction_id) const {
        if (faction_id < 0 || faction_id > 2) return false;
        auto* simulation = rts::runtime_simulation();
        const auto faction = static_cast<rts::FactionId>(faction_id);
        const std::string refusal = simulation->reinforcement_request_refusal(faction);
        if (!refusal.empty()) {
            delivery_refusal_ = String(refusal.c_str());
            return false;
        }
        delivery_refusal_ = String();
        return simulation->issue_reinforcement_request_command(faction) == 1;
    }

    void reinforcement_delivery_set_resources(int64_t faction_id, double material, double energy) const {
        if (!debug_allowed("reinforcement_delivery_set_resources")) return;
        if (faction_id < 0 || faction_id > 2) return;
        record_action("reinforcement_delivery_set_resources", {static_cast<double>(faction_id), material, energy});
        // A number that is not one changes nothing (it must not empty the stores).
        const auto materials = rts::edge::amount_from(static_cast<float>(material));
        const auto fuel = rts::edge::amount_from(static_cast<float>(energy));
        if (!materials || !fuel) return;
        rts::bridge::debug_world(*rts::runtime_simulation()).set_reinforcement_resources(static_cast<rts::FactionId>(faction_id), *materials, *fuel);
    }

    bool match_configure_key_sites(const Array& site_ids, int64_t required, int64_t hold_seconds) const {
        if (!debug_allowed("match_configure_key_sites")) return false;
        if (required <= 0 || hold_seconds <= 0 || hold_seconds > 86400) return false;
        std::vector<rts::EntityId> ids;
        ids.reserve(site_ids.size());
        for (int index = 0; index < site_ids.size(); ++index) {
            const int64_t id = site_ids[index];
            if (id < 0 || id > std::numeric_limits<rts::EntityId>::max()) return false;
            ids.push_back(static_cast<rts::EntityId>(id));
        }
        return rts::bridge::debug_world(*rts::runtime_simulation()).configure_key_site_victory(ids, static_cast<int>(required),
            static_cast<uint32_t>(hold_seconds * kTicksPerSecond));
    }

    Dictionary match_state() const {
        auto* simulation = rts::runtime_simulation();
        Dictionary state;
        state["result"] = simulation->match_result();
        state["victory_reason"] = simulation->match_victory_reason();
        state["key_sites_required"] = simulation->key_sites_required();
        state["key_sites_player"] = simulation->key_sites_held(rts::FactionId::ELITE_PRECISION);
        state["key_sites_enemy"] = simulation->key_sites_held(rts::FactionId::MASS_WARFARE);
        state["key_site_hold_player_seconds"] = simulation->key_site_hold_ticks(rts::FactionId::ELITE_PRECISION) / static_cast<double>(kTicksPerSecond);
        state["key_site_hold_enemy_seconds"] = simulation->key_site_hold_ticks(rts::FactionId::MASS_WARFARE) / static_cast<double>(kTicksPerSecond);
        state["key_site_hold_target_seconds"] = simulation->key_site_hold_ticks_required() / static_cast<double>(kTicksPerSecond);
        state["seconds"] = static_cast<float>(simulation->match_ticks()) * kTickSeconds;
        state["waves"] = simulation->ai_manager().waves_launched();
        return state;
    }

    int64_t vision_revision() const { return rts::runtime_simulation()->vision_revision(); }

    bool can_see(int64_t faction_id, double x, double y, bool airborne = false) const {
        if (faction_id < 0 || faction_id > 2) return false;
        const auto* simulation = rts::runtime_simulation();
        return rts::bridge::can_see(*simulation, static_cast<rts::FactionId>(faction_id), x, y, airborne);
    }

    Dictionary get_combat_events(int64_t after_sequence, int64_t faction_id) const {
        Dictionary state;
        Array events;
        if (after_sequence < 0 || faction_id < 0 || faction_id > 2) return state;
        const auto* simulation = rts::runtime_simulation();
        for (const auto& event : simulation->combat_events_after(after_sequence, static_cast<rts::FactionId>(faction_id))) {
            Dictionary item;
            item["sequence"] = static_cast<int64_t>(event.sequence);
            item["tick"] = event.tick;
            item["kind"] = static_cast<int>(event.kind);
            item["entity"] = event.entity;
            item["unit_type"] = event.unit_type;
            item["faction"] = event.faction;
            item["x"] = rts::edge::to_float(event.x); item["y"] = rts::edge::to_float(event.y);
            item["vx"] = rts::edge::to_float(event.velocity_x); item["vy"] = rts::edge::to_float(event.velocity_y);
            item["airborne"] = event.airborne;
            events.append(item);
        }
        state["cursor"] = static_cast<int64_t>(simulation->combat_event_cursor(static_cast<rts::FactionId>(faction_id)));
        state["tick"] = simulation->simulation_tick();
        state["events"] = events;
        return state;
    }

    // Presentation only: what this side's command network has been told.
    Dictionary get_radio_events(int64_t after_sequence, int64_t faction_id) const {
        Dictionary state;
        Array events;
        if (after_sequence < 0 || faction_id < 0 || faction_id > 2) return state;
        const auto* simulation = rts::runtime_simulation();
        const auto listener = static_cast<rts::FactionId>(faction_id);
        for (const auto& event : simulation->radio_events_after(after_sequence, listener)) {
            Dictionary item;
            item["sequence"] = static_cast<int64_t>(event.sequence);
            item["tick"] = event.tick;
            item["kind"] = static_cast<int>(event.kind);
            item["x"] = rts::edge::to_float(event.x); item["y"] = rts::edge::to_float(event.y);
            item["has_reference"] = event.has_reference;
            item["reference_x"] = rts::edge::to_float(event.reference_x);
            item["reference_y"] = rts::edge::to_float(event.reference_y);
            item["count"] = event.count;
            item["subject"] = event.subject;
            events.append(item);
        }
        state["cursor"] = static_cast<int64_t>(simulation->radio_event_cursor(listener));
        state["tick"] = simulation->simulation_tick();
        state["events"] = events;
        return state;
    }

    Dictionary vision_state(int64_t faction_id) const {
        Dictionary state;
        if (faction_id < 0 || faction_id > 2) return state;
        const auto* simulation = rts::runtime_simulation();
        const auto faction = static_cast<rts::FactionId>(faction_id);
        const auto& map = simulation->vision_map();
        const auto& cells = map.cells(faction);
        PackedByteArray bytes;
        bytes.resize(static_cast<int64_t>(cells.size()));
        if (!cells.empty()) std::memcpy(bytes.ptrw(), cells.data(), cells.size());
        PackedInt32Array seen;
        for (const auto entity : simulation->seen_enemies(faction)) seen.append(static_cast<int32_t>(entity));
        state["width"] = map.width();
        state["height"] = map.height();
        state["cells"] = bytes;
        state["seen_enemies"] = seen;
        // x, y, seconds since seen and unit type for each enemy now out of sight.
        // Fixed structures are left out: found ones stay on the map anyway.
        PackedFloat32Array last_known;
        const auto tick = simulation->simulation_tick();
        for (const auto& [id, sighting] : simulation->last_known(faction)) {
            (void)id;
            if (sighting.in_view || !sighting.mobile) continue;
            last_known.append(rts::edge::to_float(sighting.x));
            last_known.append(rts::edge::to_float(sighting.y));
            last_known.append(static_cast<float>(tick - sighting.tick) / static_cast<float>(kTicksPerSecond));
            last_known.append(static_cast<float>(sighting.unit_type));
        }
        state["last_known"] = last_known;
        PackedFloat32Array radar;
        for (const auto& contact : simulation->radar_contacts(faction)) {
            radar.append(rts::edge::to_float(contact[0])); radar.append(rts::edge::to_float(contact[1]));
        }
        state["radar_contacts"] = radar;
        return state;
    }

    // Every style and difficulty in data/ai_doctrines.json, for menus.
    Dictionary ai_styles() const {
        const auto& catalog = rts::get_ai_doctrines();
        Array doctrines, difficulties;
        for (const auto& doctrine : catalog.doctrines) {
            Dictionary entry;
            entry["key"] = String(doctrine.key.c_str());
            entry["name"] = String(doctrine.name.c_str());
            doctrines.push_back(entry);
        }
        for (const auto& difficulty : catalog.difficulties) {
            Dictionary entry;
            entry["key"] = String(difficulty.key.c_str());
            entry["name"] = String(difficulty.name.c_str());
            difficulties.push_back(entry);
        }
        Dictionary result;
        result["doctrines"] = doctrines;
        result["difficulties"] = difficulties;
        result["default_doctrine"] = String(catalog.default_doctrine.c_str());
        result["default_difficulty"] = String(catalog.default_difficulty.c_str());
        return result;
    }

    Dictionary ai_style() const {
        const auto& ai = rts::runtime_simulation()->ai_manager();
        Dictionary state;
        state["doctrine"] = String(ai.doctrine().key.c_str());
        state["doctrine_name"] = String(ai.doctrine().name.c_str());
        state["difficulty"] = String(ai.difficulty().key.c_str());
        state["difficulty_name"] = String(ai.difficulty().name.c_str());
        return state;
    }

    void match_record_set_info(const String& key, const String& value) const {
        rts::runtime_simulation()->set_match_record_info(key.utf8().get_data(), value.utf8().get_data());
    }

    Dictionary match_record_state() const {
        const auto& record = rts::runtime_simulation()->match_record();
        Dictionary state;
        state["started"] = record.started();
        state["recording"] = record.recording();
        state["finished"] = record.started() && !record.recording();
        state["commands"] = static_cast<int64_t>(record.commands().size());
        state["actions"] = static_cast<int64_t>(record.actions().size());
        state["hashes"] = static_cast<int64_t>(record.hashes().size());
        state["result"] = record.result();
        return state;
    }

    String match_record_json() const {
        return String::utf8(rts::runtime_simulation()->match_record().to_json().c_str());
    }

    static void record_action(const char* name, const std::vector<double>& args) {
        std::vector<std::optional<rts::Amount>> numbers;
        numbers.reserve(args.size());
        for (const double value : args) numbers.push_back(rts::edge::amount_from(value));
        rts::runtime_simulation()->record_external_action(name, std::move(numbers));
    }

    bool fuel_shipment_request(int64_t faction_id, bool by_sea = false) const {
        if (faction_id < 0 || faction_id > 2) return false;
        auto* simulation = rts::runtime_simulation();
        const auto faction = static_cast<rts::FactionId>(faction_id);
        const std::string refusal = simulation->fuel_shipment_refusal(faction, by_sea);
        if (!refusal.empty()) {
            simulation->note_fuel_supply_reason(faction, refusal);  // HUD text; the order is not queued
            return false;
        }
        return simulation->issue_fuel_shipment_command(faction, by_sea) == 1;
    }

    bool economy_assign_material_site(int64_t site_id, int64_t faction_id) const {
        if (!debug_allowed("economy_assign_material_site")) return false;
        if (site_id <= 0 || faction_id < 0 || faction_id > 2) return false;
        record_action("economy_assign_material_site", {static_cast<double>(site_id), static_cast<double>(faction_id)});
        return rts::bridge::debug_world(*rts::runtime_simulation()).assign_material_site(static_cast<rts::EntityId>(site_id), static_cast<rts::FactionId>(faction_id));
    }

    bool economy_assign_fuel_depot(int64_t depot_id, int64_t faction_id) const {
        if (!debug_allowed("economy_assign_fuel_depot")) return false;
        if (depot_id <= 0 || faction_id < 0 || faction_id > 2) return false;
        record_action("economy_assign_fuel_depot", {static_cast<double>(depot_id), static_cast<double>(faction_id)});
        return rts::bridge::debug_world(*rts::runtime_simulation()).assign_fuel_depot(
            static_cast<rts::EntityId>(depot_id), static_cast<rts::FactionId>(faction_id));
    }

    // Sends a unit to work on the grid: 1 capture station, 2 capture line,
    // 3 cut line, 4 repair line. Answers at once with why not, or "" when the
    // recorded order went out.
    String power_order(int64_t entity_id, int64_t faction_id, int64_t order, int64_t target) const {
        if (entity_id <= 0 || faction_id < 0 || faction_id > 2 || order < 1 || order > 4 || target <= 0 || target > 0xFFFF)
            return "INVALID POWER ORDER";
        auto* simulation = rts::runtime_simulation();
        rts::FactionId owner = rts::FactionId::ELITE_PRECISION;
        if (!simulation->get_unit_faction_id(static_cast<rts::EntityId>(entity_id), owner) ||
            static_cast<int64_t>(owner) != faction_id) return "NO UNIT TO SEND";
        const auto work = static_cast<rts::Simulation::PowerOrder>(order);
        const std::string refusal = simulation->power_order_refusal(static_cast<rts::EntityId>(entity_id), work, static_cast<uint32_t>(target));
        if (!refusal.empty()) return String(refusal.c_str());
        return simulation->issue_power_command(static_cast<rts::EntityId>(entity_id), owner, work, static_cast<uint32_t>(target)) == 1
            ? String() : String("POWER ORDER REFUSED");
    }

    Dictionary power_grid_state(int64_t faction_id) const {
        Dictionary state;
        if (faction_id < 0 || faction_id > 2) return state;
        const auto* simulation = rts::runtime_simulation();
        const rts::PowerGrid& grid = simulation->power_grid();
        const rts::PowerSupply supply = grid.supply(static_cast<int>(faction_id));
        state["active"] = grid.active();
        state["generation_mw"] = rts::edge::to_float(supply.generation_mw);
        state["demand_mw"] = rts::edge::to_float(supply.demand_mw);
        state["notice"] = String(simulation->power_notice(static_cast<rts::FactionId>(faction_id)).c_str());
        Array nodes;
        for (const auto& [id, node] : grid.nodes()) {
            Dictionary entry;
            entry["id"] = static_cast<int64_t>(id);
            entry["kind"] = static_cast<int>(node.kind);
            entry["x"] = rts::edge::to_float(node.x);
            entry["y"] = rts::edge::to_float(node.y);
            entry["owner"] = node.owner;
            entry["output_mw"] = rts::edge::to_float(node.output_mw);
            entry["demand_mw"] = rts::edge::to_float(node.demand_mw);
            entry["powered"] = node.kind == rts::PowerNodeKind::LOAD && grid.load_powered(id);
            nodes.append(entry);
        }
        state["nodes"] = nodes;
        Array lines;
        for (const auto& [id, line] : grid.lines()) {
            Dictionary entry;
            entry["id"] = static_cast<int64_t>(id);
            entry["from"] = static_cast<int64_t>(line.from);
            entry["to"] = static_cast<int64_t>(line.to);
            entry["kind"] = static_cast<int>(line.kind);
            entry["owner"] = line.owner;
            entry["intact"] = line.intact;
            entry["length"] = rts::edge::to_float(line.length);
            entry["cut_x"] = rts::edge::to_float(line.cut_x);
            entry["cut_y"] = rts::edge::to_float(line.cut_y);
            entry["repairing"] = line.repair_ticks_left > 0;
            entry["repair_remaining_ms"] = static_cast<double>(line.repair_ticks_left) * mow::sim::kTickMilliseconds;
            entry["repair_cost"] = rts::edge::to_float(grid.repair_cost(id));
            entry["repair_seconds"] = rts::edge::to_float(grid.repair_seconds(id));
            // Only this side's own errands: the enemy's moves are not shown.
            int work = 0;
            for (const auto& task : simulation->power_tasks()) {
                rts::FactionId owner = rts::FactionId::ELITE_PRECISION;
                if (task.target != id || task.order == rts::Simulation::PowerOrder::CAPTURE_STATION ||
                    !rts::runtime_simulation()->get_unit_faction_id(task.unit, owner) ||
                    static_cast<int64_t>(owner) != faction_id) continue;
                work = static_cast<int>(task.order);
            }
            entry["work"] = work;
            lines.append(entry);
        }
        state["lines"] = lines;
        return state;
    }

    Dictionary fuel_supply_state(int64_t faction_id) const {
        Dictionary state;
        if (faction_id < 0 || faction_id > 2) return state;
        const auto* simulation = rts::runtime_simulation();
        const auto faction = static_cast<rts::FactionId>(faction_id);
        state["reason"] = String(simulation->fuel_supply_reason(faction).c_str());
        state["shipment_load"] = rts::edge::to_float(rts::balance_rules().fuel.shipment_load);
        state["shipment_material_cost"] = rts::edge::to_float(rts::balance_rules().fuel.shipment_material_cost);
        state["shipment_duration_ms"] = static_cast<double>(simulation->fuel_shipment(faction)
            ? simulation->fuel_shipment(faction)->total_ticks : rts::balance_rules().fuel.shipment_estimate_ticks) * mow::sim::kTickMilliseconds;
        state["ground_fuel_burn"] = simulation->ground_fuel_burn();
        state["starved_units"] = simulation->fuel_starved_units(faction);
        if (const auto* shipment = simulation->fuel_shipment(faction)) {
            state["shipment_remaining_ms"] = static_cast<double>(shipment->remaining_ticks) * mow::sim::kTickMilliseconds;
            state["shipment_x"] = rts::edge::to_float(shipment->x);
            state["shipment_y"] = rts::edge::to_float(shipment->y);
            state["shipment_transport"] = static_cast<int64_t>(shipment->transport);
        }
        Array depots;
        for (const auto& status : simulation->fuel_depots()) {
            Dictionary depot;
            depot["id"] = static_cast<int64_t>(status.id);
            depot["x"] = rts::edge::to_float(status.x);
            depot["y"] = rts::edge::to_float(status.y);
            depot["stock"] = rts::edge::to_float(status.stock);
            depot["capacity"] = rts::edge::to_float(status.capacity);
            depot["owner"] = status.owner;
            // Only this side's own capture: the enemy's moves are not shown.
            depot["capturing"] = status.capturing && status.capturing_faction == static_cast<int>(faction_id);
            depots.append(depot);
        }
        state["depots"] = depots;
        return state;
    }

    Dictionary reinforcement_delivery_state() const {
        const auto& delivery = rts::runtime_simulation()->reinforcement_delivery();
        Dictionary state;
        state["state"] = static_cast<int>(delivery.state());
        state["owner"] = static_cast<int>(delivery.owner());   // the one side this delivery is for
        state["reason"] = delivery_refusal_.is_empty() ? String(delivery.reason().c_str()) : delivery_refusal_;
        state["x"] = rts::edge::to_float(delivery.zone_x());
        state["y"] = rts::edge::to_float(delivery.zone_y());
        state["radius"] = rts::edge::to_float(delivery.zone_radius());
        state["delivery_x"] = rts::edge::to_float(delivery.selected_x());
        state["delivery_y"] = rts::edge::to_float(delivery.selected_y());
        state["elapsed_ms"] = static_cast<double>(delivery.elapsed_ticks()) * mow::sim::kTickMilliseconds;
        state["duration_ms"] = static_cast<double>(delivery.package().delivery_ticks) * mow::sim::kTickMilliseconds;
        state["material_cost"] = rts::edge::to_float(delivery.package().material_cost);
        state["unit_type"] = static_cast<int>(delivery.package().unit_type);
        return state;
    }

    // Why the last delivery order was refused, for the HUD. Presentation only.
    mutable String delivery_refusal_;

public:
    std::unique_ptr<rts::Skirmish> skirmish_;
    String skirmish_save_replay(const String& path) {
        String resolved_path = path;
        if (path.contains("://")) resolved_path = ProjectSettings::get_singleton()->globalize_path(path);
        if(!skirmish_) return "No match";
        return skirmish_->save_replay(resolved_path.utf8().get_data()) ? String() : String(skirmish_->error().c_str());
    }
    String skirmish_verify_replay(const String& path) {
        String resolved_path = path;
        if (path.contains("://")) resolved_path = ProjectSettings::get_singleton()->globalize_path(path);
        if (session().networked()) return "A network match is under way";
        if(!skirmish_) skirmish_ = std::make_unique<rts::Skirmish>(*rts::runtime_simulation());
        return skirmish_->replay(resolved_path.utf8().get_data()) ? String() : String(skirmish_->error().c_str());
    }
    String skirmish_load(const String& path) {
        String resolved_path = path;
        if (path.begins_with("res://")) {
            String relative_path = path.substr(6);
            resolved_path = "res://" + relative_path;
            resolved_path = ProjectSettings::get_singleton()->globalize_path(resolved_path);
        }
        if (!skirmish_) skirmish_ = std::make_unique<rts::Skirmish>(*rts::runtime_simulation());
        session().leave_network();
        // A new match takes the place of the one under way, which is ended, not edited.
        if (rts::runtime_simulation()->match_under_way()) rts::runtime_simulation()->stop();
        if (!skirmish_->load(resolved_path.utf8().get_data())) return String(skirmish_->error().c_str());
        recorded_result_ = -1;
        session().new_match();
        started_ = true;
        return "";
    }
    void skirmish_update(double delta_ms) {
        // The native skirmish steps the simulation itself, so it has no part in a network match.
        if (!skirmish_ || session().networked()) return;
        skirmish_->update(delta_ms);
        if (skirmish_->result() < 0 || recorded_result_ == skirmish_->result()) return;
        if (!stats_) {
            const auto path = ProjectSettings::get_singleton()->globalize_path("user://matches");
            stats_ = std::make_unique<rts::StatsManager>(path.utf8().get_data());
        }
        const auto now = std::chrono::system_clock::now().time_since_epoch();
        const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(now).count();
        stats_->record_match(rts::MatchStats{
            skirmish_->name(), static_cast<uint64_t>(seconds), "player", "Elite Precision",
            skirmish_->result() == 0, static_cast<uint32_t>(skirmish_->checksums().size()),
            0, 0, 0, 0, 0, 0});
        recorded_result_ = skirmish_->result();
    }
    int64_t skirmish_command(int64_t type, const PackedInt32Array& ids, double x, double y, int64_t extra) {
        if (!skirmish_ || skirmish_->result() != -1 || type < 0 || type > 8 || extra < 0 || extra > UINT32_MAX) return 0;
        return submit_command(0, type, ids, x, y, extra);
    }

    // The one way an order gets in: player, command type, the units, a position and the command's
    // extra word. It is queued; the next tick applies it. Returns how many units it was accepted for.
    int64_t submit_command(int64_t player_id, int64_t type, const PackedInt32Array& ids, double x, double y, int64_t extra) const {
        if (player_id < 0 || player_id > 255 || type < 0 || type > 255 || extra < 0 || extra > UINT32_MAX) return 0;
        return static_cast<int64_t>(session().submit_command(
            static_cast<uint8_t>(player_id), static_cast<uint8_t>(type),
            std::span<const int32_t>(ids.ptr(), static_cast<size_t>(ids.size())), x, y, static_cast<uint32_t>(extra)));
    }

    // Real seconds in: runs the ticks they buy, snapshots the result, and says where the clock is.
    // {ticks: ticks run now, tick: the simulation's tick, fraction: how far into the next one}.
    Dictionary advance(double real_seconds) const {
        Dictionary frame;
        if (!started_) {
            frame["ticks"] = 0;
            frame["tick"] = static_cast<int64_t>(rts::runtime_simulation()->simulation_tick());
            frame["fraction"] = 0.0;
            return frame;
        }
        const auto result = session().advance(real_seconds);
        frame["ticks"] = result.ticks;
        frame["tick"] = static_cast<int64_t>(result.tick);
        frame["fraction"] = result.fraction;
        return frame;
    }

    // What to draw for the units the presentation lists, in that order, blended between the last
    // two ticks by the clock's fraction: positions (x, z interleaved; latest_positions are the
    // newest tick's, unblended), headings, approach poses
    // (altitude, pitch, bank; altitude -1 means none), airborne and present flags.
    Dictionary presentation_poses(const PackedInt32Array& entity_ids) const {
        rts::bridge::PresentedPoses poses;
        session().poses(std::span<const int32_t>(entity_ids.ptr(), static_cast<size_t>(entity_ids.size())), poses);
        std::vector<float> positions(poses.x.size() * 2), latest(poses.x.size() * 2);
        for (size_t index = 0; index < poses.x.size(); ++index) {
            positions[index * 2] = poses.x[index];
            positions[index * 2 + 1] = poses.y[index];
            latest[index * 2] = poses.latest_x[index];
            latest[index * 2 + 1] = poses.latest_y[index];
        }
        Dictionary view;
        view["tick"] = static_cast<int64_t>(poses.tick);
        view["fraction"] = poses.fraction;
        view["positions"] = to_packed(positions);
        view["latest_positions"] = to_packed(latest);
        view["headings"] = to_packed(poses.heading);
        view["approach"] = to_packed(poses.approach);
        view["airborne"] = to_packed(poses.airborne);
        view["present"] = to_packed(poses.present);
        return view;
    }

    // Units that appeared since the last call, as parallel packed arrays (ids, factions, unit
    // types, x/z positions). Accumulated across ticks, so a skipped frame loses nothing. Taking
    // clears the bridge's own list; the world is untouched.
    Dictionary new_entities() const {
        auto& history = session().snapshots();
        history.refresh();
        const auto added = history.take_added();
        std::vector<int32_t> ids, factions, types;
        std::vector<float> positions;
        for (const int32_t id : added) {
            const int row = history.current().index_of(id);
            if (row < 0) continue;
            const auto r = static_cast<size_t>(row);
            ids.push_back(id);
            factions.push_back(history.current().faction[r]);
            types.push_back(history.current().type[r]);
            positions.push_back(history.current().x[r]);
            positions.push_back(history.current().y[r]);
        }
        Dictionary entities;
        entities["ids"] = to_packed(ids);
        entities["factions"] = to_packed(factions);
        entities["types"] = to_packed(types);
        entities["positions"] = to_packed(positions);
        return entities;
    }

    // Ids that left the world since the last call (a recon plane that flew off the map, a unit
    // that was destroyed). A separate list from new_entities, so each consumer has its own.
    PackedInt32Array removed_entities() const {
        auto& history = session().snapshots();
        history.refresh();
        return to_packed(history.take_removed());
    }
    Dictionary skirmish_state() {
        Dictionary state;
        if (!skirmish_) return state;
        auto& simulation = *rts::runtime_simulation();
        state["result"] = skirmish_->result(); state["tick"] = simulation.simulation_tick();
        state["base"] = skirmish_->base(0);
        const auto& components = simulation.component_manager();
        state["takeoff_queue"]=static_cast<int64_t>(rts::air::takeoff_queue_size(components, skirmish_->base(0)));
        state["landing_queue"]=static_cast<int64_t>(rts::air::landing_queue_size(components, skirmish_->base(0)));
        state["runway_active"]=static_cast<int64_t>(rts::air::active_runway_operations(components, skirmish_->base(0)));
        // The fog-of-war memory is kept by the simulation (a system in the tick schedule),
        // not by whoever happens to poll: this only reads it.
        Array intelligence;
        for (const auto& intel : simulation.intelligence_records(rts::FactionId::ELITE_PRECISION)) {
            Dictionary record;
            record["id"] = intel.entity_id;
            record["x"] = rts::edge::to_float(intel.last_x);
            record["y"] = rts::edge::to_float(intel.last_y);
            record["last_seen_tick"] = static_cast<int64_t>(intel.last_seen_tick);
            record["age"] = static_cast<int64_t>(simulation.simulation_tick() - intel.last_seen_tick);
            record["freshness"] = rts::edge::to_float(intel.freshness());
            record["currently_observed"] = intel.currently_observed;
            record["stale"] = !intel.currently_observed && (simulation.simulation_tick() - intel.last_seen_tick) > 120;
            intelligence.append(record);
        }
        state["intelligence"] = intelligence;
        Array units;
        for (auto id : simulation.get_entity_list()) {
            rts::FactionId faction;
            if (simulation.get_unit_is_dead(id) || !simulation.get_unit_faction_id(id,faction)) continue;
            if (faction != rts::FactionId::ELITE_PRECISION && !simulation.is_visible_to(rts::FactionId::ELITE_PRECISION,id)) continue;
            Dictionary unit;
            unit["id"]=id; unit["faction"]=static_cast<int>(faction);
            unit["x"]=rts::edge::to_float(simulation.get_unit_x(id)); unit["y"]=rts::edge::to_float(simulation.get_unit_y(id));
            rts::Amount hp,max_hp; simulation.get_unit_health(id,hp,max_hp);
            unit["health"]=rts::edge::to_float(hp); unit["max_health"]=rts::edge::to_float(max_hp);
            unit["base"]=id==skirmish_->base(static_cast<int>(faction));
            if (faction != rts::FactionId::ELITE_PRECISION) {
                unit["intel_age"] = simulation.intelligence_age_ticks(rts::FactionId::ELITE_PRECISION, id);
                unit["intel_stale"] = simulation.is_intelligence_stale(rts::FactionId::ELITE_PRECISION, id);
            }
            unit["kind"]="ground";
            if(auto* aircraft=simulation.component_manager().get_component<rts::Aircraft>(id)) {
                unit["kind"]="air"; unit["fuel"]=rts::edge::to_float(aircraft->fuel); unit["max_fuel"]=rts::edge::to_float(aircraft->max_fuel);
                unit["safe_return"]=aircraft->safe_return; unit["status"]=static_cast<int>(aircraft->status);
                const auto cost_shown = [](rts::Amount cost) {
                    return cost == rts::Amount::max() ? std::numeric_limits<float>::infinity() : rts::edge::to_float(cost);
                };
                unit["return_energy"] = cost_shown(aircraft->predicted_return_energy);
                unit["return_material"] = cost_shown(aircraft->predicted_return_material);
                unit["return_time_ms"] = aircraft->predicted_return_time_ms
                    ? rts::edge::to_float(*aircraft->predicted_return_time_ms) : std::numeric_limits<float>::infinity();
            }
            if(auto* vessel=simulation.component_manager().get_component<rts::NavalVessel>(id)) {
                unit["kind"]="sea"; unit["fuel"]=rts::edge::to_float(vessel->fuel); unit["max_fuel"]=rts::edge::to_float(vessel->max_fuel);
                unit["stranded"]=vessel->is_stranded;
            }
            units.append(unit);
        }
        state["units"]=units;
        Array shots;
        for (const auto& projectile : simulation.projectiles()) {
            if(!projectile.active || (projectile.faction_id != rts::FactionId::ELITE_PRECISION &&
                !simulation.is_position_visible_to(rts::FactionId::ELITE_PRECISION, projectile.x, projectile.y))) continue;
            Dictionary shot; shot["faction"]=static_cast<int>(projectile.faction_id);
            shot["x"]=rts::edge::to_float(projectile.x); shot["y"]=rts::edge::to_float(projectile.y); shots.append(shot);
        }
        state["projectiles"]=shots;
        auto& production=simulation.production();
        const auto base=skirmish_->base(0);
        const auto funds=production.storages.find(base);
        if(funds!=production.storages.end()) {
            const auto& tactical = funds->second.tactical;
            state["materials"] = rts::edge::to_float(tactical.materials.current);
            state["materials_capacity"] = rts::edge::to_float(tactical.materials.max);
            state["fuel"] = rts::edge::to_float(tactical.fuel.current);
            state["fuel_capacity"] = rts::edge::to_float(tactical.fuel.capacity);
            state["power_generation_mw"] = rts::edge::to_float(tactical.power.generation_mw);
            state["power_demand_mw"] = rts::edge::to_float(tactical.power.demand_mw);
            state["power_reserve_mw"] = rts::edge::to_float(tactical.power.reserve_mw());
            state["power_deficit"] = tactical.power.in_deficit();
            float rates[3]{};
            for (const auto& [id, extractor] : production.extractors) {
                const auto node=production.resource_nodes.find(extractor.resource_node_id);
                if(extractor.storage_id==base && extractor.active && node!=production.resource_nodes.end() && !node->second.depleted)
                    rates[static_cast<int>(node->second.type)] += rts::edge::to_float(extractor.extraction_rate) * kTicksPerSecond;
            }
            state["material_income"] = rates[0]; state["fuel_income"] = rates[1];
        }
        Array queue;
        const auto line=production.production_lines.find(base);
        if(line!=production.production_lines.end()) {
            auto pending=line->second.queue;
            while(!pending.empty()) {
                Dictionary entry; entry["name"]=String(rts::get_unit_prototypes().at(pending.front().unit_type).name.c_str());
                entry["progress"]=build_fraction(pending.front()); queue.append(entry); pending.pop();
            }
        }
        state["queue"]=queue;
        Array resources;
        for (const auto& [id, node] : production.resource_nodes) {
            Dictionary resource;
            resource["id"] = id;
            resource["x"] = rts::edge::to_float(node.x);
            resource["y"] = rts::edge::to_float(node.y);
            resource["amount"] = rts::edge::to_float(node.amount);
            resource["type"] = static_cast<int>(node.type);
            resource["depleted"] = node.depleted;
            resources.append(resource);
        }
        state["resources"] = resources;
        return state;
    }

    Dictionary skirmish_stats_summary() {
        Dictionary summary;
        if (!stats_) {
            const auto path = ProjectSettings::get_singleton()->globalize_path("user://matches");
            stats_ = std::make_unique<rts::StatsManager>(path.utf8().get_data());
        }
        const auto value = stats_->get_summary();
        summary["total_matches"] = static_cast<int64_t>(value.total_matches);
        summary["total_wins"] = static_cast<int64_t>(value.total_wins);
        summary["total_losses"] = static_cast<int64_t>(value.total_losses);
        summary["average_duration_ticks"] = value.average_match_duration_ticks;
        return summary;
    }

    ~RtsExtension() override {
        stop_simulation();
    }

    void start_simulation() {
        session().leave_network();
        if (!started_) {
            rts::runtime_simulation()->start();
            session().new_match();
            started_ = true;
        }
    }

    void stop_simulation() {
        session().leave_network();
        if (started_) {
            rts::runtime_simulation()->stop();
            started_ = false;
        }
    }

    void reset_simulation() {
        session().leave_network();
        started_ = false;
        rts::runtime_simulation()->reset();
        session().new_match();
    }

    void configure_world_size(double width, double height) const {
        if (!debug_allowed("configure_world_size")) return;
        rts::bridge::configure_world_size(rts::bridge::debug_world(*rts::runtime_simulation()), width, height);
    }

    void skirmish_set_ai_enabled(bool enabled) {
        if (!debug_allowed("skirmish_set_ai_enabled")) return;
        rts::bridge::debug_world(*rts::runtime_simulation()).enable_ai(enabled);
    }

    // Presentation geometry for the range outlines: reads nothing from the match.
    static Dictionary merged_range_outline(const PackedVector2Array& centers, const PackedFloat32Array& radii,
                                           const PackedInt32Array& pieces, const PackedInt32Array& dash_phases) {
        Dictionary result;
        const int64_t count = centers.size();
        if (radii.size() != count || pieces.size() != count || dash_phases.size() != count) return result;
        std::vector<rts::bridge::RangeCircle> circles(static_cast<size_t>(count));
        for (int64_t index = 0; index < count; ++index) {
            circles[static_cast<size_t>(index)] = {centers[index].x, centers[index].y, radii[index],
                                                   pieces[index], dash_phases[index]};
        }
        const auto outline = rts::bridge::merged_range_outline(circles);
        PackedVector2Array points;
        points.resize(static_cast<int64_t>(outline.points.size()));
        for (size_t index = 0; index < outline.points.size(); ++index) {
            points.set(static_cast<int64_t>(index), Vector2(static_cast<real_t>(outline.points[index].first),
                                                            static_cast<real_t>(outline.points[index].second)));
        }
        result["points"] = points;
        result["tests"] = static_cast<int64_t>(outline.tests);
        return result;
    }

    bool is_land_position(double x, double y) const {
        return rts::bridge::is_land_position(*rts::runtime_simulation(), x, y);
    }

    void block_civilian_area(double x, double y, double radius) const {
        if (!debug_allowed("block_civilian_area")) return;
        rts::bridge::block_civilian_area(rts::bridge::debug_world(*rts::runtime_simulation()), x, y, radius);
    }

    // Real time in, whole ticks out: the frame clock (src/bridge/frame_clock.hpp) owns the
    // accumulator, the game speed and the catch-up cap. delta_ms is the frame's real time.
    void update_simulation(double delta_ms) const {
        if (started_) {
            session().advance(delta_ms / 1000.0);
        }
    }

    int64_t create_unit(double x, double y) const {
        if (!debug_allowed("create_unit")) return -1;
        return static_cast<int>(rts::bridge::create_unit(rts::bridge::debug_world(*rts::runtime_simulation()), x, y));
    }

    int64_t create_faction_base(int64_t faction_id, double x, double y) const {
        if (!debug_allowed("create_faction_base")) return -1;
        if (faction_id < 0 || faction_id > 2) return -1;
        const auto id = rts::bridge::create_faction_base(rts::bridge::debug_world(*rts::runtime_simulation()),
            static_cast<rts::FactionId>(faction_id), x, y);
        return id == rts::INVALID_ENTITY ? -1 : static_cast<int64_t>(id);
    }

    Array get_build_catalog(int64_t faction_id) const {
        Array catalog;
        if (faction_id < 0 || faction_id > 2) return catalog;
        const auto faction = static_cast<rts::FactionId>(faction_id);
        const auto& production = rts::runtime_simulation()->production();
        const auto line = rts::construction::faction_line(production, faction);
        for (const auto& [type, prototype] : rts::get_unit_prototypes()) {
            if (prototype.faction != faction || prototype.cargo_transport) continue;
            Dictionary entry;
            entry["type"] = static_cast<int>(type);
            entry["name"] = String(prototype.name.c_str());
            entry["material"] = rts::edge::to_float(rts::construction::unit_metal_cost(faction, type));
            entry["build_seconds"] = rts::edge::to_float(prototype.build_time_seconds.to_fixed());
            entry["is_aircraft"] = prototype.is_aircraft;
            // A flight-plan plane is ordered with a map click, not a plain order.
            entry["flight_plan"] = prototype.recon_loiter_ticks > 0;
            const bool airfield_ready = !prototype.is_aircraft || !prototype.requires_runway || prototype.recon_loiter_ticks > 0 ||
                rts::territory::has_active_installation(rts::runtime_simulation()->territory(), faction, rts::InstallationType::AIRFIELD);
            const auto& simulation = *rts::runtime_simulation();
            const bool delivered = simulation.needs_delivery(type);
            const std::string refusal = delivered ? simulation.delivery_refusal(faction, type) : std::string();
            entry["available"] = line != rts::INVALID_ENTITY && airfield_ready && rts::construction::can_queue_unit(production, line, faction, type) && refusal.empty();
            entry["delivered"] = delivered;
            entry["reason"] = String(refusal.c_str());
            if (delivered) {
                entry["road_reason"] = String(simulation.delivery_refusal_via(faction, type,
                    rts::Simulation::GroundTransport::ROAD).c_str());
                entry["rail_reason"] = String(simulation.delivery_refusal_via(faction, type,
                    rts::Simulation::GroundTransport::RAIL).c_str());
                entry["sea_reason"] = String(simulation.delivery_refusal_via(faction, type,
                    rts::Simulation::GroundTransport::SEA).c_str());
            }
            entry["airdrop"] = delivered && prototype.airdrop;
            entry["is_warship"] = simulation.is_warship(type);
            if (simulation.is_warship(type)) {
                const std::string naval_refusal = simulation.naval_order_refusal(faction, type);
                entry["naval_reason"] = String(naval_refusal.c_str());
                entry["available"] = naval_refusal.empty();
            }
            entry["is_structure"] = false;
            entry["nato_symbol_id"] = String(prototype.nato_symbol.c_str());
            catalog.append(entry);
        }
        for (uint8_t structure = 0; structure < 4; ++structure) {
            Dictionary entry;
            entry["type"] = 100 + static_cast<int>(structure);
            entry["structure_type"] = static_cast<int>(structure);
            entry["is_structure"] = true;
            entry["name"] = structure == 0 ? String("FORWARD OUTPOST") : structure == 1 ? String("RADAR MAST") : structure == 2 ? String("AIRFIELD") : String("FLOODLIGHT");
            entry["material"] = structure == 0 ? 300.0 : structure == 1 ? 450.0 : structure == 2 ? 600.0 : 380.0;
            entry["build_seconds"] = structure == 0 ? 20.0 : structure == 1 ? 28.0 : structure == 2 ? 36.0 : 24.0;
            entry["available"] = line != rts::INVALID_ENTITY && rts::construction::can_queue_structure(production, line, faction, structure);
            entry["icon_id"] = structure == 0 ? String("construction.fortification") : structure == 1 ? String("intel.radar") : structure == 2 ? String("infrastructure.airbase") : String("intel.sensors");
            catalog.append(entry);
        }
        return catalog;
    }

    // A structure of this kind snapped to the build grid from (x, y), and what its ground takes:
    // the site, its cell footprint and the grid (for the placement preview), whether it can be
    // built, is claimed, needs earthworks and their price.
    Dictionary get_structure_site(int64_t structure_type, double x, double y) const {
        Dictionary result;
        if (structure_type < 0 || structure_type > 3) return result;
        // A place that is not a number is no site (it must not read as the middle of the map).
        const auto at_x = rts::edge::fixed_from(static_cast<float>(x));
        const auto at_y = rts::edge::fixed_from(static_cast<float>(y));
        rts::StructureSite site{};
        bool claimed = false;
        const rts::Simulation& simulation = *rts::runtime_simulation();
        const rts::construction::BuildGrid grid = simulation.build_grid();
        rts::construction::GridFootprint cells{};
        if (at_x && at_y) {
            cells = simulation.snap_structure_site(static_cast<uint8_t>(structure_type), *at_x, *at_y);
            site = simulation.assess_structure_site(static_cast<uint8_t>(structure_type), cells.x, cells.y);
            claimed = simulation.structure_site_claimed(static_cast<uint8_t>(structure_type), cells.x, cells.y);
            result["x"] = rts::edge::to_float(cells.x);
            result["y"] = rts::edge::to_float(cells.y);
        }
        result["buildable"] = site.buildable;
        result["claimed"] = claimed;
        result["earthworks"] = site.earthworks;
        result["material"] = rts::edge::to_float(site.material);
        result["fuel"] = rts::edge::to_float(site.fuel);
        result["seconds"] = std::bit_cast<float>(site.seconds.bits());
        // The footprint in whole build cells, and the grid it stands on.
        const float half_x = rts::edge::to_float(cells.half_x), half_y = rts::edge::to_float(cells.half_y);
        result["cells_x"] = cells.cells_x;
        result["cells_y"] = cells.cells_y;
        result["footprint_x"] = half_x * 2.0f;
        result["footprint_y"] = half_y * 2.0f;
        result["cell"] = rts::edge::to_float(grid.cell());
        result["grid_west"] = rts::edge::to_float(grid.west);
        result["grid_north"] = rts::edge::to_float(grid.north);
        // Half-extents of ground that stays walkable around the structure: its footprint, the
        // navigation cells it closes, and one clear cell for the builder to stand on.
        const float cell = rts::edge::to_float(simulation.pathfinding().cell_extent());
        result["clearance_x"] = half_x + cell * 1.5f;
        result["clearance_y"] = half_y + cell * 1.5f;
        result["claim_margin"] = 0.0f;   // footprints may meet edge to edge
        return result;
    }

    // Every earthworks job under way, on every line: where it is levelling (its cell footprint),
    // how far it has got and whose it is. For the earthmovers drawn on the site; one read a frame.
    Array get_active_earthworks() const {
        Array jobs;
        const rts::Simulation& simulation = *rts::runtime_simulation();
        for (const auto& [id, line] : simulation.production().production_lines) {
            (void)id;
            if (line.queue.empty()) continue;
            const auto& entry = line.queue.front();
            if (entry.type != rts::ConstructionQueueEntry::Type::BUILDING || entry.structure_type != rts::EARTHWORKS_JOB ||
                entry.done_ticks == 0) continue;
            const auto cells = simulation.snap_structure_site(entry.graded_structure, entry.target_x, entry.target_y);
            if (cells.cells_x == 0) continue;
            Dictionary job;
            job["x"] = rts::edge::to_float(cells.x);
            job["y"] = rts::edge::to_float(cells.y);
            job["half_x"] = rts::edge::to_float(cells.half_x);
            job["half_y"] = rts::edge::to_float(cells.half_y);
            job["structure_type"] = static_cast<int64_t>(entry.graded_structure);
            job["faction"] = static_cast<int64_t>(entry.faction_id);
            job["progress"] = build_fraction(entry);
            jobs.append(job);
        }
        return jobs;
    }

    int64_t get_terrain_revision() const {
        return rts::runtime_simulation()->terrain().revision();
    }

    PackedFloat32Array get_terrain_heights() const {
        const auto& heights = rts::runtime_simulation()->terrain().data();
        PackedFloat32Array result;
        result.resize(static_cast<int64_t>(heights.size()));
        for (size_t index = 0; index < heights.size(); ++index) result.set(static_cast<int64_t>(index), rts::edge::to_float(heights[index]));
        return result;
    }

    bool queue_faction_structure(int64_t faction_id, int64_t structure_type, double x, double y) const {
        if (faction_id < 0 || faction_id > 2 || structure_type < 0 || structure_type > 3) return false;
        return rts::bridge::queue_structure(*rts::runtime_simulation(), static_cast<rts::FactionId>(faction_id),
                                            static_cast<uint8_t>(structure_type), x, y);
    }

    // An engineer is told to build something at a site (a unit type below 100, a
    // structure from 100). The simulation walks it there and places the order when it
    // arrives; `queued` adds to the engineer's list instead of replacing it.
    bool issue_engineer_build(int64_t engineer_id, int64_t faction_id, int64_t build_type, double x, double y, bool queued = false) const {
        if (engineer_id <= 0 || faction_id < 0 || faction_id > 2 || build_type < 0 || build_type > 355) return false;
        return rts::bridge::engineer_build(*rts::runtime_simulation(), static_cast<rts::EntityId>(engineer_id),
            static_cast<rts::FactionId>(faction_id), static_cast<uint16_t>(build_type), x, y, queued);
    }

    // The engineer's builds, in the order it will do them; the first is under way.
    Array get_pending_builds(int64_t engineer_id) const {
        Array builds;
        if (engineer_id <= 0) return builds;
        const auto* waiting = rts::runtime_simulation()->component_manager().get_component<rts::EngineerBuilds>(
            static_cast<rts::EntityId>(engineer_id));
        if (!waiting) return builds;
        for (const auto& build : waiting->list) {
            Dictionary entry;
            entry["type"] = static_cast<int64_t>(build.build_type);
            entry["x"] = rts::edge::to_float(build.target.x); entry["y"] = rts::edge::to_float(build.target.y);
            entry["approach_x"] = rts::edge::to_float(build.approach.x); entry["approach_y"] = rts::edge::to_float(build.approach.y);
            entry["started"] = build.started;
            builds.append(entry);
        }
        return builds;
    }

    // What engineers have handed to the production line since entry `after_index` of the
    // log. Keep `total` and pass it next time; nothing is consumed by asking.
    Dictionary get_placed_builds(int64_t after_index) const {
        Dictionary result;
        Array items;
        const auto& log = rts::runtime_simulation()->placed_builds();
        for (size_t index = static_cast<size_t>(std::max<int64_t>(after_index, 0)); index < log.size(); ++index) {
            Dictionary entry;
            entry["engineer"] = static_cast<int64_t>(log[index].engineer);
            entry["type"] = static_cast<int64_t>(log[index].build_type);
            entry["x"] = rts::edge::to_float(log[index].target.x); entry["y"] = rts::edge::to_float(log[index].target.y);
            items.append(entry);
        }
        result["items"] = items;
        result["total"] = static_cast<int64_t>(log.size());
        return result;
    }

    // Starts a match from a scenario in data/scenarios/<id>/: the whole initial world is
    // built by the simulation in one fixed order (terrain, bases, engineers, sites, grid,
    // ports, the generated roads, villages and buildings, the AI, the victory rule). The
    // map size is the scale of the scenario's authored 40 km. A non-empty doctrine or
    // difficulty overrides the scenario's AI style. Returns {ok, error}.
    Dictionary scenario_start(const String& scenario_id, int64_t map_size_km = 40, bool ai_assault = true,
                              const String& ai_doctrine = String(), const String& ai_difficulty = String()) {
        Dictionary result;
        result["ok"] = false;
        rts::ScenarioDefinition definition;
        const std::string path = rts::host_io().data_path("scenarios/" + std::string(scenario_id.utf8().get_data()) + "/scenario.json");
        std::string problem = map_size_km > 0 ? rts::content::load_scenario(path, definition, static_cast<double>(map_size_km) / 40.0)
                                              : std::string("the map size must be positive");
        if (problem.empty()) {
            if (!ai_doctrine.is_empty()) definition.sides[1].ai_doctrine = ai_doctrine.utf8().get_data();
            if (!ai_difficulty.is_empty()) definition.sides[1].ai_difficulty = ai_difficulty.utf8().get_data();
            rts::WorldBuildOptions options;
            options.ai_assault = ai_assault;
            // A new match takes the place of the one under way, which is ended, not edited.
            session().leave_network();
            if (rts::runtime_simulation()->match_under_way()) rts::runtime_simulation()->stop();
            problem = rts::WorldSetup(*rts::runtime_simulation()).build(definition, options);
        }
        if (!problem.empty()) {
            result["error"] = String(problem.c_str());
            return result;
        }
        session().new_match();
        session().set_match_content(definition);   // what a network match compares the hash of
        started_ = true;
        result["ok"] = true;
        return result;
    }

    // What the simulation built that the presentation must draw but cannot work out: each
    // side's base and engineer, and the generated layout (civilian buildings as five numbers
    // each: x, y, type, scale in permille, yaw in 65536ths of a turn; village power feeders).
    Dictionary world_manifest() const {
        Dictionary manifest;
        const auto* simulation = rts::runtime_simulation();
        const auto& summary = simulation->world_summary();
        manifest["built"] = summary.built;
        Array sides;
        for (int side = 0; side < 2; ++side) {
            Dictionary entry;
            entry["faction"] = summary.faction[side];
            entry["base"] = static_cast<int64_t>(summary.base[side]);
            entry["engineer"] = static_cast<int64_t>(summary.engineer[side]);
            sides.append(entry);
        }
        manifest["sides"] = sides;
        const auto& layout = simulation->layout();
        PackedFloat32Array buildings;
        for (const auto& building : layout.buildings) {
            buildings.append(rts::edge::to_float(building.x));
            buildings.append(rts::edge::to_float(building.y));
            buildings.append(static_cast<float>(building.type));
            buildings.append(static_cast<float>(building.scale_permille));
            buildings.append(static_cast<float>(building.yaw_turns));
        }
        manifest["buildings"] = buildings;
        manifest["roads"] = static_cast<int64_t>(layout.roads_built);
        manifest["villages"] = static_cast<int64_t>(layout.villages_generated);
        Array feeder_nodes, feeder_lines;
        const auto& grid = simulation->power_grid();
        for (const uint32_t id : layout.feeder_ids) {
            const auto node = grid.nodes().find(id);
            const auto line = grid.lines().find(id);
            if (node == grid.nodes().end() || line == grid.lines().end()) continue;
            Dictionary n;
            n["id"] = static_cast<int64_t>(id);
            n["x"] = rts::edge::to_float(node->second.x);
            n["y"] = rts::edge::to_float(node->second.y);
            feeder_nodes.append(n);
            Dictionary l;
            l["id"] = static_cast<int64_t>(id);
            l["from"] = static_cast<int64_t>(line->second.from);
            l["to"] = static_cast<int64_t>(line->second.to);
            l["steel"] = line->second.kind == rts::PowerLineKind::STEEL;
            feeder_lines.append(l);
        }
        manifest["feeder_nodes"] = feeder_nodes;
        manifest["feeder_lines"] = feeder_lines;
        return manifest;
    }

    bool queue_faction_unit(int64_t faction_id, int64_t unit_type, double x, double y) const {
        if (faction_id < 0 || faction_id > 2 || unit_type < 0 || unit_type > 255) return false;
        return rts::bridge::queue_unit(*rts::runtime_simulation(), static_cast<rts::FactionId>(faction_id),
                                       static_cast<rts::UnitType>(unit_type), x, y);
    }

    bool validate_structure_placement(int64_t structure_type, double x, double y) const {
        if (structure_type < 0 || structure_type > 3) return false;
        const auto at_x = rts::edge::fixed_from(static_cast<float>(x));
        const auto at_y = rts::edge::fixed_from(static_cast<float>(y));
        return at_x && at_y && rts::runtime_simulation()->validate_structure_placement(
            static_cast<uint8_t>(structure_type), *at_x, *at_y);
    }

    // Where a structure order goes for a click at (x, y) that is `tolerance` metres inexact:
    // that place, one near it, or Vector2.INF when it is refused. The simulation decides.
    Vector2 resolve_structure_site(int64_t engineer_id, int64_t structure_type, double x, double y, double tolerance) const {
        const Vector2 refused(std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity());
        if (structure_type < 0 || structure_type > 3) return refused;
        const auto engineer = engineer_id > 0 ? static_cast<rts::EntityId>(engineer_id) : rts::INVALID_ENTITY;
        const auto place = rts::bridge::resolve_structure_site(*rts::runtime_simulation(), engineer,
            static_cast<uint8_t>(structure_type), x, y, tolerance);
        if (!place) return refused;
        // Always the snapped site, so the order, its marker and the structure stand in one place.
        return Vector2(rts::edge::to_float(place->x), rts::edge::to_float(place->y));
    }

    bool validate_engineer_placement(double x, double y) const {
        const auto at_x = rts::edge::fixed_from(static_cast<float>(x));
        const auto at_y = rts::edge::fixed_from(static_cast<float>(y));
        return at_x && at_y && rts::runtime_simulation()->validate_engineer_placement(*at_x, *at_y);
    }

    bool validate_road_placement(double start_x, double start_y, double end_x, double end_y) const {
        const auto from_x = rts::edge::fixed_from(static_cast<float>(start_x));
        const auto from_y = rts::edge::fixed_from(static_cast<float>(start_y));
        const auto to_x = rts::edge::fixed_from(static_cast<float>(end_x));
        const auto to_y = rts::edge::fixed_from(static_cast<float>(end_y));
        return from_x && from_y && to_x && to_y &&
            rts::runtime_simulation()->validate_road_placement(*from_x, *from_y, *to_x, *to_y);
    }

    bool queue_road(int64_t engineer_id, int64_t faction_id, double start_x, double start_y,
                    double end_x, double end_y) const {
        if (engineer_id <= 0 || faction_id < 0 || faction_id > 2) return false;
        return rts::bridge::queue_road(*rts::runtime_simulation(), static_cast<rts::EntityId>(engineer_id),
            static_cast<rts::FactionId>(faction_id), start_x, start_y, end_x, end_y);
    }

    PackedFloat32Array get_road_segments() const {
        PackedFloat32Array segments;
        for (const auto& segment : rts::runtime_simulation()->road_network().segments()) {
            if (!segment.completed) continue;
            segments.append(static_cast<float>(segment.id));
            segments.append(rts::edge::to_float(segment.start_x));
            segments.append(rts::edge::to_float(segment.start_y));
            segments.append(rts::edge::to_float(segment.end_x));
            segments.append(rts::edge::to_float(segment.end_y));
            segments.append(rts::edge::to_float(segment.width));
        }
        return segments;
    }

    int64_t get_faction_production_line(int64_t faction_id) const {
        if (faction_id < 0 || faction_id > 2) return -1;
        return static_cast<int64_t>(rts::construction::faction_line(rts::runtime_simulation()->production(), static_cast<rts::FactionId>(faction_id)));
    }

    Array get_production_queue(int64_t line_id) const {
        Array queue;
        if (line_id <= 0) return queue;
        const auto& production = rts::runtime_simulation()->production();
        const auto line = production.production_lines.find(static_cast<rts::EntityId>(line_id));
        if (line == production.production_lines.end()) return queue;
        auto pending = line->second.queue;
        int index = 0;
        while (!pending.empty()) {
            const auto& item = pending.front();
            Dictionary entry;
            entry["index"] = index++;
            entry["type"] = item.type == rts::ConstructionQueueEntry::Type::BUILDING ? 100 + static_cast<int>(item.structure_type) : static_cast<int>(item.unit_type);
            entry["is_structure"] = item.type == rts::ConstructionQueueEntry::Type::BUILDING;
            entry["name"] = item.display_name.empty() ? String(rts::get_unit_prototypes().at(item.unit_type).name.c_str()) : String(item.display_name.c_str());
            entry["progress"] = build_fraction(item);
            entry["remaining_seconds"] = static_cast<float>(item.total_ticks - item.done_ticks) * kTickSeconds;
            entry["reserved_material"] = rts::edge::to_float(item.total_cost_metal);
            entry["reserved_fuel"] = rts::edge::to_float(item.total_cost_fuel);
            entry["target_x"] = rts::edge::to_float(item.target_x);
            entry["target_y"] = rts::edge::to_float(item.target_y);
            queue.append(entry);
            pending.pop();
        }
        return queue;
    }

    Dictionary get_hud_state(int64_t faction_id, int64_t storage_id, int64_t selected_entity_id,
                             double fob_x, double fob_y, bool include_fob) const {
        Dictionary state;
        if (faction_id < 0 || faction_id > 2) return state;

        state["tick_ms"] = get_simulation_tick_ms();
        state["tactical_resources"] = economy_get_tactical_resources(storage_id);
        state["build_catalog"] = get_build_catalog(faction_id);
        state["production_queue"] = get_production_queue(get_faction_production_line(faction_id));
        state["selected_health"] = selected_entity_id > 0 ? get_unit_health(selected_entity_id) : Array();
        state["selected_off_road"] = selected_entity_id > 0 ? get_unit_off_road_state(selected_entity_id) : PackedFloat32Array();
        state["fob_installation"] = include_fob ? territory_get_installation_info(fob_x, fob_y) : Array();
        return state;
    }

    bool destroy_resource_site(int64_t entity_id, double x, double y) const {
        if (entity_id <= 0) return false;
        auto* simulation = rts::runtime_simulation();
        rts::FactionId faction;
        if (!simulation->get_unit_faction_id(static_cast<rts::EntityId>(entity_id), faction)) return false;
        return rts::bridge::destroy_site(*simulation, static_cast<rts::EntityId>(entity_id), faction, x, y);
    }

    PackedInt32Array get_entity_ids() const {
        PackedInt32Array ids;
        const auto entities = rts::runtime_simulation()->get_entity_list();
        ids.resize(static_cast<int>(entities.size()));
        for (int index = 0; index < ids.size(); ++index) ids[index] = static_cast<int32_t>(entities[index]);
        return ids;
    }

    // [tick, fraction]: the last completed simulation tick and how far the
    // clock has run toward the next one (0 to 1), for frame interpolation.
    bool set_game_speed(double scale) const { return frame_clock().set_speed(scale); }
    double get_game_speed() const { return frame_clock().speed(); }
    bool is_multiplayer_session() const { return session().networked(); }

    // A network match on the world scenario_start has just built, before any tick. Both machines
    // call scenario_start with the same arguments; then one hosts (player 0) and one joins
    // (player 1). Each answers "" or why not, and net_status says how it goes from there.
    String net_host(const String& address, int64_t port, int64_t input_delay_ticks = 3) {
        if (port < 1 || port > 65535 || input_delay_ticks < 1 || input_delay_ticks > 100) return "bad port or input delay";
        rts::bridge::NetSettings settings;
        settings.input_delay_ticks = static_cast<uint32_t>(input_delay_ticks);
        return String(session().host_network(address.utf8().get_data(), static_cast<uint16_t>(port), settings).c_str());
    }
    String net_join(const String& host, int64_t port, int64_t input_delay_ticks = 3) {
        if (port < 1 || port > 65535 || input_delay_ticks < 1 || input_delay_ticks > 100) return "bad port or input delay";
        rts::bridge::NetSettings settings;
        settings.input_delay_ticks = static_cast<uint32_t>(input_delay_ticks);
        return String(session().join_network(host.utf8().get_data(), static_cast<uint16_t>(port), settings).c_str());
    }
    // The lobby, before either player builds the world (mow/net/lobby.hpp). Hosting and
    // joining answer "" or why not; lobby_status says how it goes from there. Once it says
    // "started", call scenario_start with its map size and then net_start_from_lobby.
    String lobby_host(const String& address, int64_t port, const String& name, int64_t map_size_km, int64_t input_delay_ticks) {
        if (port < 1 || port > 65535) return "the port must be from 1 to 65535";
        if (map_size_km < 1 || map_size_km > mow::net::kMaxLobbyMapKm || input_delay_ticks < 1 ||
            input_delay_ticks > mow::net::kMaxLobbyDelayTicks) return "those match settings cannot be used";
        mow::net::LobbySettings settings;
        settings.map_size_km = static_cast<uint16_t>(map_size_km);
        settings.input_delay_ticks = static_cast<uint8_t>(input_delay_ticks);
        return String::utf8(session().host_lobby(address.utf8().get_data(), static_cast<uint16_t>(port),
                                                 name.utf8().get_data(), settings).c_str());
    }
    String lobby_join(const String& host, int64_t port, const String& name) {
        if (port < 1 || port > 65535) return "the port must be from 1 to 65535";
        return String::utf8(session().join_lobby(host.utf8().get_data(), static_cast<uint16_t>(port),
                                                 name.utf8().get_data()).c_str());
    }
    void lobby_update(double delta_seconds) { session().update_lobby(delta_seconds); }
    Dictionary lobby_status() const {
        Dictionary view;
        const mow::net::Lobby* lobby = session().lobby();
        view["active"] = lobby != nullptr;
        if (!lobby) return view;
        view["state"] = String(mow::net::lobby_state_name(lobby->state()));
        view["end"] = String(mow::net::lobby_end_name(lobby->end()));
        view["message"] = String::utf8(lobby->message().c_str());
        view["is_host"] = lobby->is_host();
        view["name"] = String::utf8(lobby->local_name().c_str());
        view["peer_name"] = String::utf8(lobby->peer_name().c_str());
        view["ready"] = lobby->local_ready();
        view["peer_ready"] = lobby->peer_ready();
        view["can_start"] = lobby->can_start();
        view["has_settings"] = lobby->has_settings();
        view["map_size_km"] = static_cast<int64_t>(lobby->settings().map_size_km);
        view["input_delay_ticks"] = static_cast<int64_t>(lobby->settings().input_delay_ticks);
        return view;
    }
    bool lobby_set_settings(int64_t map_size_km, int64_t input_delay_ticks) {
        mow::net::Lobby* lobby = session().lobby();
        if (!lobby || map_size_km < 1 || map_size_km > mow::net::kMaxLobbyMapKm || input_delay_ticks < 1 ||
            input_delay_ticks > mow::net::kMaxLobbyDelayTicks) return false;
        mow::net::LobbySettings settings;
        settings.map_size_km = static_cast<uint16_t>(map_size_km);
        settings.input_delay_ticks = static_cast<uint8_t>(input_delay_ticks);
        return lobby->set_settings(settings);
    }
    bool lobby_set_ready(bool ready) { return session().lobby() && session().lobby()->set_ready(ready); }
    bool lobby_start() { return session().lobby() && session().lobby()->start(); }
    void lobby_leave() { session().close_lobby(); }
    // After scenario_start built the world from a started lobby's settings.
    String net_start_from_lobby() {
        return String::utf8(session().begin_network_from_lobby(rts::bridge::NetSettings{}).c_str());
    }

    // Leaves the match and stops its world.
    void net_leave() {
        if (!session().networked()) return;
        session().leave_network();
        started_ = false;
    }
    Dictionary net_status() const {
        const rts::bridge::NetStatus status = session().network_status();
        Dictionary view;
        view["phase"] = String(rts::bridge::phase_name(status.phase));
        view["message"] = String(status.message.c_str());
        view["player"] = static_cast<int64_t>(status.local_player);
        view["tick"] = static_cast<int64_t>(status.tick);
        view["confirmed_tick"] = static_cast<int64_t>(status.confirmed_tick);
        view["desync_tick"] = static_cast<int64_t>(status.desync_tick);
        view["waiting_for"] = static_cast<int64_t>(status.waiting_for);
        view["silent_seconds"] = status.silent_seconds;
        view["silence_limit_seconds"] = status.silence_limit_seconds;
        return view;
    }
    // The whole-state hash, as sixteen hexadecimal digits. About 9 ms on a large match: a
    // diagnostic, not something to ask every frame.
    String state_hash() const {
        return String::num_uint64(rts::runtime_simulation()->full_state_hash(), 16).lpad(16, "0");
    }

    PackedFloat64Array get_tick_clock() const {
        PackedFloat64Array clock;
        clock.resize(2);
        const auto* simulation = rts::runtime_simulation();
        clock.set(0, simulation ? static_cast<double>(simulation->simulation_tick()) : 0.0);
        clock.set(1, simulation ? std::clamp(frame_clock().fraction(), 0.0, 1.0) : 0.0);
        return clock;
    }

    Dictionary transport_route(int64_t faction_id, int64_t mode) const {
        Dictionary result;
        if (faction_id < 0 || faction_id >= 3 || mode < 1 || mode > 2) return result;
        const auto route = rts::runtime_simulation()->transport_route(
            static_cast<rts::FactionId>(faction_id), static_cast<rts::Simulation::GroundTransport>(mode));
        result["enabled"] = route.enabled;
        result["entry"] = Vector2(rts::edge::to_float(route.entry_x), rts::edge::to_float(route.entry_y));
        result["terminal"] = Vector2(rts::edge::to_float(route.terminal_x), rts::edge::to_float(route.terminal_y));
        return result;
    }

    bool order_ground_transport(int64_t faction_id, int64_t unit_type, int64_t mode) const {
        if (faction_id < 0 || faction_id >= 3 || unit_type < 0 || unit_type > 255 || mode < 1 || mode > 3) return false;
        record_action("order_ground_transport", {static_cast<double>(faction_id), static_cast<double>(unit_type), static_cast<double>(mode)});
        if (mode == 3) {
            // A sea order picks the best port the side holds (port 0).
            return rts::runtime_simulation()->issue_sea_delivery_command(
                static_cast<rts::FactionId>(faction_id), static_cast<rts::UnitType>(unit_type), 0) == 1;
        }
        return rts::runtime_simulation()->issue_ground_transport_command(
            static_cast<rts::FactionId>(faction_id), static_cast<rts::UnitType>(unit_type),
            static_cast<rts::Simulation::GroundTransport>(mode)) == 1;
    }

    // The attackable facility of the visible enemy port nearest a point, or -1.
    int64_t port_attack_target(int64_t faction_id, double x, double y) const {
        if (faction_id < 0 || faction_id >= 3) return -1;
        const auto at_x = rts::edge::fixed_from(static_cast<float>(x));
        const auto at_y = rts::edge::fixed_from(static_cast<float>(y));
        if (!at_x || !at_y) return -1;
        const auto target = rts::runtime_simulation()->port_attack_target(
            static_cast<rts::FactionId>(faction_id), *at_x, *at_y);
        return target == rts::INVALID_ENTITY ? -1 : static_cast<int64_t>(target);
    }

    // A warship ordered at the nearest port the side holds.
    bool order_naval_unit(int64_t faction_id, int64_t unit_type) const {
        if (faction_id < 0 || faction_id >= 3 || unit_type < 0 || unit_type > 255) return false;
        record_action("order_naval_unit", {static_cast<double>(faction_id), static_cast<double>(unit_type)});
        return rts::runtime_simulation()->issue_naval_command(
            static_cast<rts::FactionId>(faction_id), static_cast<rts::UnitType>(unit_type)) == 1;
    }

    // Every port's true state, for the presentation to remember what it saw.
    Array ports_state() const {
        Array ports;
        for (const auto& [id, port] : rts::runtime_simulation()->port_network().ports()) {
            Dictionary entry;
            entry["id"] = static_cast<int64_t>(id);
            entry["x"] = rts::edge::to_float(port.x);
            entry["y"] = rts::edge::to_float(port.y);
            entry["berth"] = Vector2(rts::edge::to_float(port.berth_x), rts::edge::to_float(port.berth_y));
            entry["entry"] = Vector2(rts::edge::to_float(port.entry_x), rts::edge::to_float(port.entry_y));
            entry["owner"] = port.owner;
            entry["claimant"] = port.claimant;
            entry["hold"] = std::clamp(static_cast<double>(port.hold_ticks) / rts::balance_rules().ports.hold_ticks, 0.0, 1.0);
            entry["hp"] = rts::edge::to_float(port.hp);
            entry["max_hp"] = rts::edge::to_float(rts::balance_rules().ports.max_health);
            entry["destroyed"] = port.destroyed;
            ports.append(entry);
        }
        return ports;
    }

    // Every Materials site's true holder, for the presentation to remember;
    // the map shows only the holder it had when last seen.
    Array material_sites_state(int64_t player_id) const {
        Array sites;
        for (const auto& status : rts::runtime_simulation()->material_sites()) {
            Dictionary site;
            site["id"] = static_cast<int64_t>(status.id);
            site["owner"] = status.owner;
            site["capturing"] = status.capturing && status.capturing_faction == static_cast<int>(player_id);
            sites.append(site);
        }
        return sites;
    }

    bool landing_zone_set(int64_t faction_id, double x, double y) const {
        if (!debug_allowed("landing_zone_set")) return false;
        if (faction_id < 0 || faction_id >= 3) return false;
        record_action("landing_zone_set", {static_cast<double>(faction_id), x, y});
        const auto at_x = rts::edge::fixed_from(static_cast<float>(x));
        const auto at_y = rts::edge::fixed_from(static_cast<float>(y));
        if (!at_x || !at_y) return false;
        return rts::bridge::debug_world(*rts::runtime_simulation()).set_landing_zone(static_cast<rts::FactionId>(faction_id), *at_x, *at_y);
    }

    // Empty when this unit can be dropped at this point now, else why not.
    // `count` is the stick size, 1 to balance_rules().transport.max_paradrop_stick.
    String paradrop_refusal(int64_t faction_id, int64_t unit_type, double x, double y, int64_t count = 1) const {
        if (faction_id < 0 || faction_id > 2 || unit_type < 0 || unit_type > 255) return String("UNKNOWN UNIT");
        const int stick = static_cast<int>(std::clamp<int64_t>(count, -1, 255));
        return String(rts::bridge::paradrop_refusal(*rts::runtime_simulation(), static_cast<rts::FactionId>(faction_id),
            static_cast<rts::UnitType>(unit_type), x, y, stick).c_str());
    }

    // Orders a paratroop drop as a recorded command, which runs on the next
    // tick. Answers at once with the refusal, or "" when the order was sent.
    String order_paradrop(int64_t faction_id, int64_t unit_type, double x, double y, int64_t count = 1) const {
        const String refusal = paradrop_refusal(faction_id, unit_type, x, y, count);
        if (!refusal.is_empty()) return refusal;
        if (rts::bridge::issue_paradrop(*rts::runtime_simulation(), static_cast<rts::FactionId>(faction_id),
                static_cast<rts::UnitType>(unit_type), x, y, static_cast<int>(count)) == 0) {
            return String("ORDER NOT SENT");
        }
        return String();
    }

    // Other sides' finished airfields that this player can see right now, as
    // x, y pairs. The presentation remembers them once seen, as it does depots.
    PackedFloat32Array enemy_airfields_in_sight(int64_t player_id) const {
        PackedFloat32Array result;
        if (player_id < 0 || player_id > 2) return result;
        const auto player = static_cast<rts::FactionId>(player_id);
        const auto& simulation = *rts::runtime_simulation();
        const float half_length = rts::edge::to_float(rts::structure_site_rules(2).footprint_y) * 0.5f;
        for (const auto& installation : rts::territory::active_installations(rts::runtime_simulation()->territory())) {
            if (installation.faction == player || installation.type != rts::InstallationType::AIRFIELD) continue;
            const float x = rts::edge::to_float(installation.x), y = rts::edge::to_float(installation.y);
            bool seen = false;
            for (const float along : {0.0f, -half_length, half_length}) {
                seen = seen || rts::bridge::can_see(simulation, player, x, y + along, false);
            }
            if (!seen) continue;
            result.append(x);
            result.append(y);
        }
        return result;
    }

    // The transport rule for one faction: whether it is on, where forces land,
    // and every force still on its way, soonest first.
    Dictionary delivery_state(int64_t faction_id) const {
        Dictionary state;
        if (faction_id < 0 || faction_id >= 3) return state;
        const auto faction = static_cast<rts::FactionId>(faction_id);
        const auto& simulation = *rts::runtime_simulation();
        state["enabled"] = simulation.forces_by_transport();
        rts::Fixed site_x, site_y;
        const bool site = simulation.landing_site(faction, site_x, site_y);
        state["has_site"] = site;
        if (site) {
            state["x"] = rts::edge::to_float(site_x);
            state["y"] = rts::edge::to_float(site_y);
        }
        Array inbound;
        std::vector<rts::Simulation::InboundForce> own;
        for (const auto& force : simulation.inbound_forces()) {
            if (force.faction == faction) own.push_back(force);
        }
        std::sort(own.begin(), own.end(), [](const auto& a, const auto& b) { return a.arrive_tick < b.arrive_tick; });
        for (const auto& force : own) {
            Dictionary entry;
            entry["type"] = static_cast<int>(force.type);
            entry["route_mode"] = static_cast<int>(force.route_mode);
            entry["order_id"] = static_cast<int64_t>(force.order_id);
            entry["airdrop"] = force.airdrop;
            entry["count"] = force.count;
            entry["released"] = force.released;
            if (force.airdrop) {
                entry["x"] = rts::edge::to_float(force.drop_x);
                entry["y"] = rts::edge::to_float(force.drop_y);
            } else if (force.route_mode == 1 || force.route_mode == 2) {
                const auto route = simulation.transport_route(faction,
                    static_cast<rts::Simulation::GroundTransport>(force.route_mode));
                entry["entry"] = Vector2(rts::edge::to_float(route.entry_x), rts::edge::to_float(route.entry_y));
                entry["terminal"] = Vector2(rts::edge::to_float(route.terminal_x), rts::edge::to_float(route.terminal_y));
                const auto elapsed = simulation.simulation_tick() > force.launch_tick
                    ? simulation.simulation_tick() - force.launch_tick : 0;
                const auto duration = force.arrive_tick > force.launch_tick
                    ? force.arrive_tick - force.launch_tick : 1;
                entry["progress"] = std::clamp(static_cast<double>(elapsed) / static_cast<double>(duration), 0.0, 1.0);
                entry["in_transit"] = simulation.simulation_tick() >= force.launch_tick;
            }
            if (force.route_mode == 3) {
                entry["port_id"] = static_cast<int64_t>(force.port_id);
                if (const auto* port = simulation.port_network().port(force.port_id)) {
                    entry["entry"] = Vector2(rts::edge::to_float(port->entry_x), rts::edge::to_float(port->entry_y));
                    entry["terminal"] = Vector2(rts::edge::to_float(port->berth_x), rts::edge::to_float(port->berth_y));
                }
                entry["in_transit"] = force.transport != rts::INVALID_ENTITY;
            }
            entry["remaining_ms"] = force.arrive_tick > simulation.simulation_tick()
                ? static_cast<double>(force.arrive_tick - simulation.simulation_tick()) * mow::sim::kTickMilliseconds : 0.0;
            inbound.append(entry);
        }
        state["inbound"] = inbound;
        state["airdrops_lost"] = simulation.paradrops_lost(faction);
        state["ships_lost"] = simulation.ships_lost(faction);
        return state;
    }

    // Presentation-only native approach altitude (AGL), pitch and bank. A -1
    // altitude means the unit uses the normal airborne/ground presentation.
    PackedFloat32Array get_aircraft_approach_poses(const PackedInt32Array& entity_ids) const {
        PackedFloat32Array poses;
        poses.resize(entity_ids.size() * 3);
        const auto& simulation = *rts::runtime_simulation();
        for (int index = 0; index < entity_ids.size(); ++index) {
            const auto pose = rts::bridge::approach_of(simulation, static_cast<rts::EntityId>(entity_ids[index]));
            poses.set(index*3, pose.altitude);
            poses.set(index*3+1, pose.pitch);
            poses.set(index*3+2, pose.bank);
        }
        return poses;
    }

    PackedFloat32Array get_unit_range_profile(int64_t entity_id) const {
        PackedFloat32Array ranges;
        ranges.resize(3);
        auto& sim = *rts::runtime_simulation();
        const auto* data = sim.component_manager().get_component<rts::UnitData>(static_cast<rts::EntityId>(entity_id));
        const auto* weapon = sim.component_manager().get_component<rts::Weapon>(static_cast<rts::EntityId>(entity_id));
        ranges.set(0, weapon && weapon->damage > rts::Amount::zero() ? rts::edge::to_float(weapon->range) : 0.0f);
        ranges.set(1, data ? rts::edge::to_float(data->view_range) : 0.0f);
        ranges.set(2, data ? rts::edge::to_float(data->intel_range) : 0.0f);
        return ranges;
    }

    PackedByteArray get_airborne_flags(const PackedInt32Array& entity_ids) const {
        PackedByteArray flags;
        flags.resize(entity_ids.size());
        auto& simulation = *rts::runtime_simulation();
        for (int index = 0; index < entity_ids.size(); ++index) {
            const auto* aircraft = simulation.component_manager().get_component<rts::Aircraft>(
                static_cast<rts::EntityId>(entity_ids[index]));
            const bool airborne = aircraft && aircraft->status != rts::Aircraft::Status::ON_GROUND &&
                aircraft->status != rts::Aircraft::Status::QUEUED_FOR_TAKEOFF &&
                aircraft->status != rts::Aircraft::Status::CRASHED;
            flags.set(index, airborne ? 1 : 0);
        }
        return flags;
    }

    // Presented units whose entity is gone, such as a recon plane that left the map.
    PackedInt32Array get_removed_entities(const PackedInt32Array& entity_ids) const {
        PackedInt32Array removed;
        auto& simulation = *rts::runtime_simulation();
        std::unordered_set<int32_t> live;
        for (const auto entity_id : simulation.get_entity_list()) live.insert(static_cast<int32_t>(entity_id));
        for (int index = 0; index < entity_ids.size(); ++index) {
            if (!live.contains(entity_ids[index])) removed.append(entity_ids[index]);
        }
        return removed;
    }

    Array get_unpresented_entities(const PackedInt32Array& known_entity_ids) const {
        std::unordered_set<int32_t> known;
        known.reserve(static_cast<size_t>(known_entity_ids.size()));
        for (int index = 0; index < known_entity_ids.size(); ++index) {
            if (known_entity_ids[index] > 0) known.insert(known_entity_ids[index]);
        }

        Array entities;
        auto& simulation = *rts::runtime_simulation();
        for (const auto entity_id : simulation.get_entity_list()) {
            const auto id = static_cast<int32_t>(entity_id);
            if (id <= 0 || known.contains(id)) continue;
            rts::FactionId faction_id;
            if (!simulation.get_unit_faction_id(entity_id, faction_id)) continue;
            Dictionary entity;
            entity["id"] = id;
            entity["faction_id"] = static_cast<int>(faction_id);
            const auto* data = simulation.component_manager().get_component<rts::UnitData>(entity_id);
            entity["unit_type"] = data ? data->unit_type : -1;
            entity["x"] = rts::edge::to_float(simulation.get_unit_x(entity_id));
            entity["y"] = rts::edge::to_float(simulation.get_unit_y(entity_id));
            entities.append(entity);
        }
        return entities;
    }

    void move_units_formation(
        const PackedInt32Array& entity_ids,
        double center_x,
        double center_y,
        double spacing) const {
        if (!debug_allowed("move_units_formation")) return;
        std::vector<double> args{center_x, center_y, spacing};
        for (int64_t index = 0; index < entity_ids.size(); ++index) args.push_back(entity_ids[index]);
        record_action("move_units_formation", std::move(args));
        const auto ids = rts::bridge::formation_ids(ids_of(entity_ids));
        if (!ids) return;
        rts::bridge::move_formation(rts::bridge::debug_world(*rts::runtime_simulation()), *ids, center_x, center_y, spacing);
    }

    int64_t issue_move_commands(
        const PackedInt32Array& entity_ids,
        int64_t player_id,
        double center_x,
        double center_y,
        double spacing,
        bool queued) const {
        const auto side = rts::bridge::faction_of(player_id);
        const auto ids = rts::bridge::order_ids(ids_of(entity_ids));
        if (!side || !ids) return 0;
        return static_cast<int>(rts::bridge::issue_move(*rts::runtime_simulation(), *ids, *side, center_x, center_y,
                                                       spacing, queued));
    }

    int64_t issue_stop_commands(const PackedInt32Array& entity_ids, int64_t player_id) const {
        const auto side = rts::bridge::faction_of(player_id);
        const auto ids = rts::bridge::order_ids(ids_of(entity_ids));
        if (!side || !ids) return 0;
        return static_cast<int>(rts::runtime_simulation()->issue_stop_commands(*ids, *side));
    }

    int64_t issue_attack_commands(
        const PackedInt32Array& entity_ids,
        int64_t player_id,
        int64_t target_entity_id
    ) const {
        const auto side = rts::bridge::faction_of(player_id);
        const auto target = rts::bridge::target_id(target_entity_id);
        const auto ids = rts::bridge::order_ids(ids_of(entity_ids));
        if (!side || !target || !ids) return 0;
        return static_cast<int>(rts::runtime_simulation()->issue_attack_commands(*ids, *side, *target));
    }

    int64_t issue_build_commands(
        const PackedInt32Array& entity_ids,
        int64_t player_id,
        double x,
        double y,
        int64_t unit_type
    ) const {
        const auto side = rts::bridge::faction_of(player_id);
        const auto ids = rts::bridge::order_ids(ids_of(entity_ids));
        if (unit_type < 0 || unit_type > 255 || !side || !ids) return 0;
        return static_cast<int>(rts::bridge::issue_build(*rts::runtime_simulation(), *ids, *side, x, y, unit_type));
    }

    int64_t issue_harvest_commands(
        const PackedInt32Array& entity_ids,
        int64_t player_id,
        double x,
        double y
    ) const {
        const auto side = rts::bridge::faction_of(player_id);
        const auto ids = rts::bridge::order_ids(ids_of(entity_ids));
        if (!side || !ids) return 0;
        return static_cast<int>(rts::bridge::issue_harvest(*rts::runtime_simulation(), *ids, *side, x, y));
    }

    int64_t issue_install_commands(const PackedInt32Array& entity_ids, int64_t player_id,
                                   double x, double y, int64_t installation_type) const {
        const auto side = rts::bridge::faction_of(player_id);
        const auto ids = rts::bridge::order_ids(ids_of(entity_ids));
        if (!side || !ids || installation_type < 0 || installation_type > 255) return 0;
        return static_cast<int>(rts::bridge::issue_install(*rts::runtime_simulation(), *ids, *side, x, y,
            static_cast<rts::InstallationType>(installation_type)));
    }

    int64_t create_unit_with_type(double x, double y, int64_t unit_type, int64_t faction_id) {
        if (!debug_allowed("create_unit_with_type")) return -1;
        record_action("create_unit_with_type", {x, y, static_cast<double>(unit_type), static_cast<double>(faction_id)});
        return rts::bridge::create_unit_with_type(rts::bridge::debug_world(*rts::runtime_simulation()), x, y,
            static_cast<rts::UnitType>(static_cast<int>(unit_type)),
            static_cast<rts::FactionId>(static_cast<int>(faction_id)));
    }

    void destroy_unit(int64_t entity_id) const {
        if (!debug_allowed("destroy_unit")) return;
        rts::bridge::debug_world(*rts::runtime_simulation()).destroy_unit(static_cast<rts::EntityId>(entity_id));
    }

    int64_t get_entity_count() const {
        return static_cast<int>(rts::runtime_simulation()->entity_count());
    }

    double get_simulation_tick_ms() const {
        return frame_clock().last_tick_ms();
    }

    double get_unit_x(int64_t entity_id) const {
        return rts::edge::to_float(rts::runtime_simulation()->get_unit_x(static_cast<rts::EntityId>(entity_id)));
    }

    double get_unit_y(int64_t entity_id) const {
        return rts::edge::to_float(rts::runtime_simulation()->get_unit_y(static_cast<rts::EntityId>(entity_id)));
    }

    PackedFloat32Array get_unit_position(int64_t entity_id) const {
        PackedFloat32Array position;
        position.resize(2);
        position.set(0, static_cast<float>(get_unit_x(entity_id)));
        position.set(1, static_cast<float>(get_unit_y(entity_id)));
        return position;
    }

    PackedFloat32Array get_unit_positions(const PackedInt32Array& entity_ids) const {
        PackedFloat32Array positions;
        if (entity_ids.size() > rts::bridge::kMaxBatchEntities) return positions;
        positions.resize(entity_ids.size() * 2);
        const auto* simulation = rts::runtime_simulation();
        for (int64_t index = 0; index < entity_ids.size(); ++index) {
            const auto entity = static_cast<rts::EntityId>(entity_ids[index]);
            positions.set(index * 2, rts::edge::to_float(simulation->get_unit_x(entity)));
            positions.set(index * 2 + 1, rts::edge::to_float(simulation->get_unit_y(entity)));
        }
        return positions;
    }

    PackedFloat32Array get_unit_headings(const PackedInt32Array& entity_ids) const {
        PackedFloat32Array headings;
        if (entity_ids.size() > rts::bridge::kMaxBatchEntities) return headings;
        headings.resize(entity_ids.size());
        const auto* simulation = rts::runtime_simulation();
        for (int64_t index = 0; index < entity_ids.size(); ++index) {
            headings.set(index, rts::edge::radians(simulation->get_unit_heading(static_cast<rts::EntityId>(entity_ids[index]))));
        }
        return headings;
    }

    PackedFloat32Array get_unit_transforms(const PackedInt32Array& entity_ids) const {
        const auto positions = get_unit_positions(entity_ids);
        const auto headings = get_unit_headings(entity_ids);
        if (positions.size() != entity_ids.size() * 2 || headings.size() != entity_ids.size()) {
            return PackedFloat32Array();
        }
        PackedFloat32Array transforms;
        transforms.resize(entity_ids.size() * 3);
        for (int index = 0; index < entity_ids.size(); ++index) {
            transforms.set(index * 3, positions[index * 2]);
            transforms.set(index * 3 + 1, positions[index * 2 + 1]);
            transforms.set(index * 3 + 2, headings[index]);
        }
        return transforms;
    }

    PackedFloat32Array get_unit_steering_state(int64_t entity_id) const {
        PackedFloat32Array state;
        mow::sim::Angle heading, desired_heading;
        rts::Fixed speed;
        if (!rts::runtime_simulation()->get_unit_steering_state(
                static_cast<rts::EntityId>(entity_id), heading, desired_heading, speed)) {
            return state;
        }
        state.resize(3);
        state.set(0, rts::edge::radians(heading));
        state.set(1, rts::edge::radians(desired_heading));
        state.set(2, rts::edge::to_float(speed));
        return state;
    }

    bool has_unit_move_target(int64_t entity_id) const {
        return rts::runtime_simulation()->has_move_target(static_cast<rts::EntityId>(entity_id));
    }

    // Presentation-only: the remaining route of each of the player's own units
    // as simulation (x, y) points, starting at the unit and ending at its
    // arrival point. The result is parallel to entity_ids; an entry is empty
    // when that unit has no move order or belongs to someone else.
    Array get_unit_routes(const PackedInt32Array& entity_ids, int64_t player_id) const {
        constexpr int ROUTE_CAPACITY = 128;
        constexpr int64_t MAX_ROUTE_QUERIES = 512;
        Array routes;
        const int64_t count = std::min<int64_t>(entity_ids.size(), MAX_ROUTE_QUERIES);
        for (int64_t entry = 0; entry < count; ++entry) {
            routes.append(to_vector2s(rts::bridge::visible_route(*rts::runtime_simulation(),
                entity_ids[entry], static_cast<int>(player_id), ROUTE_CAPACITY)));
        }
        return routes;
    }

    // Per queried unit: its current destination, then each queued waypoint,
    // in driving order. Empty for an idle unit or another player's unit.
    Array get_unit_waypoints(const PackedInt32Array& entity_ids, int64_t player_id) const {
        constexpr int WAYPOINT_CAPACITY = 32;
        constexpr int64_t MAX_WAYPOINT_QUERIES = 512;
        Array result;
        const int64_t count = std::min<int64_t>(entity_ids.size(), MAX_WAYPOINT_QUERIES);
        for (int64_t entry = 0; entry < count; ++entry) {
            result.append(to_vector2s(rts::bridge::visible_waypoints(*rts::runtime_simulation(),
                entity_ids[entry], static_cast<int>(player_id), WAYPOINT_CAPACITY)));
        }
        return result;
    }

    // The queried units with every other living member of the player's groups among them: a
    // ground vehicle is selected, like it is ordered, with its whole group.
    PackedInt32Array get_whole_groups(const PackedInt32Array& entity_ids, int64_t player_id) const {
        constexpr int64_t MAX_GROUP_QUERIES = 512;
        PackedInt32Array result;
        if (player_id < 0 || player_id > 2) return result;
        std::vector<rts::EntityId> units;
        const int64_t count = std::min<int64_t>(entity_ids.size(), MAX_GROUP_QUERIES);
        for (int64_t entry = 0; entry < count; ++entry) {
            if (entity_ids[entry] >= 0) units.push_back(static_cast<rts::EntityId>(entity_ids[entry]));
        }
        for (const rts::EntityId unit : rts::runtime_simulation()->with_whole_groups(units, static_cast<rts::FactionId>(player_id))) {
            result.append(static_cast<int32_t>(unit));
        }
        return result;
    }

    PackedFloat32Array get_unit_off_road_state(int64_t entity_id) const {
        PackedFloat32Array state;
        rts::Amount wear;
        rts::Fixed distance, speed_multiplier;
        if (!rts::runtime_simulation()->get_unit_off_road_state(
                static_cast<rts::EntityId>(entity_id), wear, distance, speed_multiplier)) {
            return state;
        }
        state.resize(3);
        state.set(0, rts::edge::to_float(wear));
        state.set(1, rts::edge::to_float(distance));
        state.set(2, rts::edge::to_float(speed_multiplier));
        return state;
    }

    Dictionary map_loader_load_map(const String& path) {
        String resolved_path = path;
        if (path.begins_with("res://")) {
            String relative_path = path.substr(6);
            resolved_path = "res://" + relative_path;
            resolved_path = ProjectSettings::get_singleton()->globalize_path(resolved_path);
        }
        std::filesystem::path fs_path(resolved_path.utf8().get_data());
        rts::MapLoader loader;
        auto result = loader.load_map(fs_path);
        
        Dictionary dict;
        if (result.has_value()) {
            const auto& map_data = result.value();
            dict["ok"] = true;
            dict["id"] = String(map_data.id.c_str());
            dict["name"] = String(map_data.name.c_str());
            dict["description"] = String(map_data.description.c_str());
            dict["author"] = String(map_data.author.c_str());
            dict["map_version"] = String(map_data.map_version.c_str());
            dict["width"] = map_data.width;
            dict["height"] = map_data.height;
            dict["tile_size"] = map_data.tile_size;
            dict["max_elevation"] = map_data.max_elevation;
            dict["tiles_x"] = map_data.tiles_x;
            dict["tiles_y"] = map_data.tiles_y;
            
            PackedFloat32Array spawn_x_list;
            PackedFloat32Array spawn_y_list;
            PackedStringArray spawn_faction_list;
            for (const auto& spawn : map_data.spawn_points) {
                spawn_x_list.append(spawn.x);
                spawn_y_list.append(spawn.y);
                spawn_faction_list.append(String(spawn.faction.c_str()));
            }
            dict["spawn_x"] = spawn_x_list;
            dict["spawn_y"] = spawn_y_list;
            dict["spawn_faction"] = spawn_faction_list;
            
            PackedInt32Array landmass_ids;
            PackedFloat32Array landmass_center_x;
            PackedFloat32Array landmass_center_y;
            PackedFloat32Array landmass_size_x;
            PackedFloat32Array landmass_size_y;
            
            for (const auto& biome_entry : map_data.biomes) {
                String key(biome_entry.first.c_str());
                if (key.begins_with("landmass_")) {
                    String num_str = key.substr(9);
                    landmass_ids.append(num_str.to_int());
                }
            }
            
            for (const auto& center : map_data.landmass_centers) {
                landmass_center_x.append(center.first);
                landmass_center_y.append(center.second);
            }
            for (const auto& size : map_data.landmass_sizes) {
                landmass_size_x.append(size.first);
                landmass_size_y.append(size.second);
            }
            
            dict["landmass_ids"] = landmass_ids;
            dict["landmass_center_x"] = landmass_center_x;
            dict["landmass_center_y"] = landmass_center_y;
            dict["landmass_size_x"] = landmass_size_x;
            dict["landmass_size_y"] = landmass_size_y;
            
            Array player_units;
            Array ai_units;
            for (const auto& entity : map_data.initial_entities) {
                Dictionary entity_dict;
                entity_dict["entity_id"] = String(entity.id.c_str());
                entity_dict["type"] = String(entity.type.c_str());
                entity_dict["content_id"] = String(entity.content_id.c_str());
                entity_dict["unit_type"] = entity.unit_type;
                if (String(entity.id.c_str()).begins_with("player_")) {
                    player_units.append(entity_dict);
                } else if (String(entity.id.c_str()).begins_with("ai_")) {
                    ai_units.append(entity_dict);
                }
            }
            dict["player_units"] = player_units;
            dict["ai_units"] = ai_units;
        } else {
            dict["ok"] = false;
            std::string error_msg = "Map load failed";
            const auto& errors = loader.get_errors();
            if (!errors.empty()) {
                error_msg += ": ";
                for (size_t i = 0; i < errors.size(); ++i) {
                    if (i > 0) error_msg += "; ";
                    error_msg += errors[i].message;
                    if (!errors[i].field.empty()) {
                        error_msg += " (field: " + errors[i].field + ")";
                    }
                }
            }
            dict["error"] = String(error_msg.c_str());
        }
        
        return dict;
    }

    int economy_get_resource_node_count() const {
        return static_cast<int>(rts::runtime_simulation()->production().resource_nodes.size());
    }
    
    Array economy_get_tactical_resources(int64_t storage_id) const {
        const auto* resources = rts::economy::tactical_resources(rts::runtime_simulation()->production(),
            static_cast<rts::EntityId>(storage_id));
        if (!resources) return Array();
        Array info;
        info.append(rts::edge::to_float(resources->materials.current));
        info.append(rts::edge::to_float(resources->materials.max));
        info.append(rts::edge::to_float(resources->fuel.current));
        info.append(rts::edge::to_float(resources->fuel.capacity));
        info.append(rts::edge::to_float(resources->power.generation_mw));
        info.append(rts::edge::to_float(resources->power.demand_mw));
        info.append(rts::edge::to_float(resources->power.reserve_mw()));
        return info;
    }


    Array get_unit_health(int64_t entity_id) const {
        rts::Amount current, max;
        if (!rts::runtime_simulation()->get_unit_health(static_cast<rts::EntityId>(entity_id), current, max)) {
            return Array();
        }
        Array info;
        info.append(rts::edge::to_float(current));
        info.append(rts::edge::to_float(max));
        return info;
    }

    String get_unit_display_name(int64_t entity_id) const {
        if (entity_id <= 0 || entity_id > INT32_MAX) return String();
        const auto* data = rts::runtime_simulation()->component_manager()
            .get_component<rts::UnitData>(static_cast<rts::EntityId>(entity_id));
        if (!data) return String();
        const auto& prototypes = rts::get_unit_prototypes();
        const auto it = prototypes.find(static_cast<rts::UnitType>(data->unit_type));
        return it == prototypes.end() ? String() : String(it->second.name.c_str());
    }

    String get_unit_visual_id(int64_t unit_type) const {
        if (unit_type < 0 || unit_type > 255) return String();
        const auto& prototypes = rts::get_unit_prototypes();
        const auto it = prototypes.find(static_cast<rts::UnitType>(unit_type));
        return it == prototypes.end() ? String() : String(it->second.visual_id.c_str());
    }

    bool set_expected_visual_pack(const String& pack_id, int64_t pack_version, const String& sha256) const {
        if (pack_id.is_empty() || sha256.length() != 64 || pack_version < 0) return false;
        // A network match declares it in its handshake and refuses a peer that draws with
        // another one.
        session().set_visual_pack({pack_id.utf8().get_data(), static_cast<uint32_t>(pack_version), sha256.utf8().get_data()});
        return true;
    }

private:
    bool started_ = false;
    int recorded_result_ = -1;
    std::unique_ptr<rts::StatsManager> stats_;
};

void initialize_rts_extension_module(ModuleInitializationLevel level) {
    // The simulation reads data files and logs through this; see util/host_io.hpp.
    rts::content::install_file_host_io();
    if (level == MODULE_INITIALIZATION_LEVEL_SCENE) {
        debug_bridge = read_debug_request();
        GDREGISTER_CLASS(RtsExtension);
    }
}

void uninitialize_rts_extension_module(ModuleInitializationLevel level) {
    (void)level;
}

extern "C" GDExtensionBool GDE_EXPORT rts_extension_library_init(
    GDExtensionInterfaceGetProcAddress get_proc_address,
    GDExtensionClassLibraryPtr library,
    GDExtensionInitialization *initialization
) {
    GDExtensionBinding::InitObject init(get_proc_address, library, initialization);
    init.register_initializer(initialize_rts_extension_module);
    init.register_terminator(uninitialize_rts_extension_module);
    init.set_minimum_library_initialization_level(MODULE_INITIALIZATION_LEVEL_SCENE);
    return init.init();
}
