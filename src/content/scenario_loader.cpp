#include "content/scenario_loader.hpp"

#include <bit>
#include <cmath>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>

#include "content/json/json_parser.hpp"
#include "edge/numbers.hpp"
#include "util/host_io.hpp"

namespace rts::content {

namespace {

using data::JsonValue;

std::string read_json(const std::filesystem::path& path, JsonValue& out) {
    const auto text = host_io().read_text(path.generic_string());
    if (!text) return "cannot read " + path.generic_string();
    auto parsed = data::JsonParser::parse(*text);
    if (!parsed || parsed->type() != JsonValue::Type::Object) return path.generic_string() + " is not a JSON object";
    out = std::move(*parsed);
    return {};
}

// Small readers: a missing field reads as its default, a wrong type as a failure the caller reports.
struct Reader {
    std::string error;
    double scale = 1.0;

    void fail(const std::string& what) { if (error.empty()) error = what; }

    // A length or a position is read at single precision first, as it always has been, and then taken
    // to the nearest 1/65536. One that is not a number, or is beyond any map, refuses the scenario:
    // there is no place to put in its stead.
    float narrowed(double value, const char* key) {
        // (Checked before the cut to single precision, which is undefined for a number too large for it.)
        if (value > -1.0e12 && value < 1.0e12) return static_cast<float>(value);
        fail(std::string("'") + key + "' is not a usable number of metres");
        return 0.0f;
    }
    Fixed metres(float value, const char* key) {
        if (const auto exact = edge::fixed_from(value)) return *exact;
        fail(std::string("'") + key + "' is not a usable number of metres");
        return Fixed::zero();
    }
    Fixed metres(double value, const char* key) { return metres(narrowed(value, key), key); }
    // One number, multiplied by the map scale if asked.
    Fixed length(const JsonValue& object, const char* key, double fallback, double factor = 1.0) {
        return metres(number(object, key, fallback) * factor, key);
    }

    double number(const JsonValue& object, const char* key, double fallback) {
        const auto value = object.get(key);
        if (!value) return fallback;
        if (value->type() != JsonValue::Type::Number) { fail(std::string("'") + key + "' must be a number"); return fallback; }
        return value->as_number().to_double();
    }
    int integer(const JsonValue& object, const char* key, int fallback) {
        const double value = number(object, key, fallback);
        if (!std::isfinite(value) || value != std::floor(value)) { fail(std::string("'") + key + "' must be a whole number"); return fallback; }
        return static_cast<int>(value);
    }
    bool boolean(const JsonValue& object, const char* key, bool fallback) {
        const auto value = object.get(key);
        if (!value) return fallback;
        if (value->type() != JsonValue::Type::Bool) { fail(std::string("'") + key + "' must be true or false"); return fallback; }
        return value->as_bool();
    }
    std::string text(const JsonValue& object, const char* key) {
        const auto value = object.get(key);
        if (!value) return {};
        if (value->type() != JsonValue::Type::String) { fail(std::string("'") + key + "' must be a string"); return {}; }
        return value->as_string();
    }
    // [x, y] as the file writes them.
    bool pair(const JsonValue& object, const char* key, double& x, double& y) {
        const auto value = object.get(key);
        if (!value || value->type() != JsonValue::Type::Array || value->array_size() != 2) {
            fail(std::string("'") + key + "' must be a pair [x, y]");
            return false;
        }
        const auto& both = value->as_array();
        if (both[0].type() != JsonValue::Type::Number || both[1].type() != JsonValue::Type::Number) {
            fail(std::string("'") + key + "' must hold numbers");
            return false;
        }
        x = both[0].as_number().to_double();
        y = both[1].as_number().to_double();
        return true;
    }
    // [x, y] in metres, scaled.
    bool point(const JsonValue& object, const char* key, Fixed& x, Fixed& y, bool scaled = true) {
        double first = 0.0, second = 0.0;
        if (!pair(object, key, first, second)) return false;
        const double factor = scaled ? scale : 1.0;
        x = metres(first * factor, key);
        y = metres(second * factor, key);
        return error.empty();
    }
    const std::vector<JsonValue>& list(const JsonValue& object, const char* key) {
        static const std::vector<JsonValue> none;
        const auto value = object.get(key);
        if (!value) return none;
        if (value->type() != JsonValue::Type::Array) { fail(std::string("'") + key + "' must be a list"); return none; }
        // The parser returns the child by value; keep it alive for the caller.
        kept.push_back(*value);
        return kept.back().as_array();
    }
    std::deque<JsonValue> kept;
};

}  // namespace

std::string load_scenario(const std::string& scenario_file, ScenarioDefinition& out, double scale) {
    out = ScenarioDefinition{};
    if (!std::isfinite(scale) || scale <= 0.0) return "the map scale must be positive";
    const std::filesystem::path file(scenario_file);
    const std::filesystem::path directory = file.parent_path();
    const auto beside = [&directory](const std::string& relative) { return (directory / relative).lexically_normal(); };

    JsonValue root;
    if (auto problem = read_json(file, root); !problem.empty()) return problem;
    Reader r;
    r.scale = scale;
    if (r.integer(root, "version", 0) != 2) return "scenario version must be 2";
    out.id = r.text(root, "id");
    if (out.id.empty()) return "a scenario needs an id";

    const auto theater = root.get("theater");
    if (!theater) return "a scenario needs a theater";
    r.point(*theater, "size", out.world_width, out.world_height);
    for (const JsonValue& entry : r.list(*theater, "landmasses")) {
        ScenarioLandmass landmass;
        landmass.id = r.text(entry, "id");
        r.point(entry, "center", landmass.center_x, landmass.center_y);
        r.point(entry, "size", landmass.width, landmass.height);
        out.landmasses.push_back(landmass);
    }
    const std::string terrain = r.text(*theater, "terrain");
    if (!terrain.empty()) out.terrain_path = beside(terrain).generic_string();
    out.terrain_scale = r.length(*theater, "terrain_scale", 1.0, scale);

    if (const auto economy = root.get("economy")) {
        if (const auto start = economy->get("start")) {
            out.start_materials = edge::clamped_amount_from_data(r.number(*start, "materials", 0.0));
            out.start_fuel = edge::clamped_amount_from_data(r.number(*start, "fuel", 0.0));
        }
        if (const auto reinforcements = economy->get("reinforcements")) {
            out.reinforcement_zone_radius = r.length(*reinforcements, "zone_radius", 0.0);
        }
    }

    for (const JsonValue& entry : r.list(root, "sides")) {
        ScenarioSide side;
        side.faction = r.integer(entry, "faction", 0);
        const std::string role = r.text(entry, "role");
        if (role != "player" && role != "ai") r.fail("a side's role must be 'player' or 'ai'");
        side.is_ai = role == "ai";
        r.point(entry, "spawn", side.spawn_x, side.spawn_y);
        if (const auto engineer = entry.get("engineer")) {
            side.engineer_type = r.integer(*engineer, "type", 8);
            side.engineer_search.gate_offset_m = r.length(*engineer, "gate_offset_m", 31.0);
            side.engineer_search.ring_step_m = r.length(*engineer, "ring_step_m", 500.0);
            side.engineer_search.rings = r.integer(*engineer, "rings", 8);
        }
        if (const auto ai = entry.get("ai")) {
            side.ai_doctrine = r.text(*ai, "doctrine");
            side.ai_difficulty = r.text(*ai, "difficulty");
            if (const auto assault = ai->get("assault")) {
                side.has_assault = true;
                const auto area = assault->get("search_area");
                if (!area || area->type() != JsonValue::Type::Array || area->array_size() != 4) {
                    r.fail("'search_area' must hold four numbers");
                } else {
                    const auto& box = area->as_array();
                    side.assault.min_x = r.metres(box[0].as_number().to_double() * scale, "search_area");
                    side.assault.min_y = r.metres(box[1].as_number().to_double() * scale, "search_area");
                    side.assault.max_x = r.metres(box[2].as_number().to_double() * scale, "search_area");
                    side.assault.max_y = r.metres(box[3].as_number().to_double() * scale, "search_area");
                }
                side.assault.first_wave = r.integer(*assault, "first_wave", 6);
                side.assault.wave_growth = r.integer(*assault, "wave_growth", 4);
                side.assault.max_wave = r.integer(*assault, "max_wave", 24);
            }
        }
        out.sides.push_back(side);
    }

    if (const auto rules = root.get("rules")) {
        out.forces_by_transport = r.boolean(*rules, "forces_by_transport", false);
        out.ground_vehicles_burn_fuel = r.boolean(*rules, "ground_vehicles_burn_fuel", false);
    }

    if (const auto transport = root.get("transport")) {
        for (const JsonValue& entry : r.list(*transport, "routes")) {
            if (!entry.get("faction")) r.fail("a route needs its 'faction'");
            for (const auto& [name, mode] : {std::pair<const char*, int>{"road", 1}, {"rail", 2}}) {
                const auto route = entry.get(name);
                if (!route) continue;
                ScenarioRoute definition;
                definition.faction = r.integer(entry, "faction", 0);
                definition.mode = mode;
                if (r.point(*route, "entry", definition.entry_x, definition.entry_y) &&
                    r.point(*route, "terminal", definition.terminal_x, definition.terminal_y)) {
                    out.routes.push_back(definition);
                }
            }
        }
    }

    for (const JsonValue& entry : r.list(root, "ports")) {
        ScenarioPort port;
        port.id = static_cast<uint32_t>(r.integer(entry, "id", 0));
        r.point(entry, "quay", port.quay_x, port.quay_y);
        r.point(entry, "berth", port.berth_x, port.berth_y);
        r.point(entry, "entry", port.entry_x, port.entry_y);
        port.owner = r.integer(entry, "owner", -1);
        out.ports.push_back(port);
    }

    if (const auto victory = root.get("victory")) {
        out.victory.type = r.text(*victory, "type");
        for (const JsonValue& id : r.list(*victory, "key_sites")) out.victory.key_sites.push_back(static_cast<uint32_t>(id.as_number().to_double()));
        out.victory.required = r.integer(*victory, "required", 0);
        out.victory.hold_seconds = r.integer(*victory, "hold_seconds", 0);
    }

    // Files this one names.
    const std::string sites_name = r.text(root, "sites");
    if (!sites_name.empty()) {
        JsonValue sites;
        if (auto problem = read_json(beside(sites_name), sites); !problem.empty()) return problem;
        for (const JsonValue& entry : r.list(sites, "sites")) {
            ScenarioSite site;
            site.id = static_cast<uint32_t>(r.integer(entry, "id", 0));
            const std::string kind = r.text(entry, "kind");
            if (kind != "materials" && kind != "fuel_depot") r.fail("a site's kind must be 'materials' or 'fuel_depot'");
            site.kind = kind == "fuel_depot" ? ScenarioSite::Kind::FUEL_DEPOT : ScenarioSite::Kind::MATERIALS;
            r.point(entry, "position", site.x, site.y);
            site.amount = edge::clamped_amount_from_data(r.number(entry, "amount", 0.0));
            site.owner = r.integer(entry, "owner", -1);
            out.sites.push_back(site);
        }
    }
    const std::string grid_name = r.text(root, "power_grid");
    if (!grid_name.empty()) {
        JsonValue grid;
        if (auto problem = read_json(beside(grid_name), grid); !problem.empty()) return problem;
        const auto kind_of = [&r](const std::string& name, bool line) {
            if (line) return name == "steel" ? 1 : 0;
            if (name == "station") return 0;
            return name == "load" ? 2 : 1;
        };
        for (const JsonValue& entry : r.list(grid, "nodes")) {
            ScenarioPowerNode node;
            node.id = static_cast<uint32_t>(r.integer(entry, "id", 0));
            node.kind = kind_of(r.text(entry, "kind"), false);
            r.point(entry, "position", node.x, node.y);
            node.owner = r.integer(entry, "owner", -1);
            node.output_mw = edge::clamped_amount_from_data(r.number(entry, "output_mw", 0.0));
            node.demand_mw = edge::clamped_amount_from_data(r.number(entry, "demand_mw", 0.0));
            out.power_nodes.push_back(node);
        }
        for (const JsonValue& entry : r.list(grid, "lines")) {
            ScenarioPowerLine line;
            line.id = static_cast<uint32_t>(r.integer(entry, "id", 0));
            line.from = static_cast<uint32_t>(r.integer(entry, "from", 0));
            line.to = static_cast<uint32_t>(r.integer(entry, "to", 0));
            line.kind = kind_of(r.text(entry, "kind"), true);
            line.owner = r.integer(entry, "owner", -1);
            for (const JsonValue& bend : r.list(entry, "via")) {
                if (bend.type() != JsonValue::Type::Array || bend.array_size() != 2) { r.fail("a 'via' bend must be a pair"); continue; }
                line.via.push_back(r.metres(bend.as_array()[0].as_number().to_double() * scale, "via"));
                line.via.push_back(r.metres(bend.as_array()[1].as_number().to_double() * scale, "via"));
            }
            out.power_lines.push_back(line);
        }
    }

    const std::string layout_name = r.text(root, "layout");
    if (!layout_name.empty()) {
        JsonValue file;
        if (auto problem = read_json(beside(layout_name), file); !problem.empty()) return problem;
        LayoutDefinition& layout = out.layout;
        layout.present = true;
        layout.seed = static_cast<uint64_t>(r.number(file, "seed", 7700.0));
        // (A scale too large or too small for any map has already been refused with the places it scales.)
        if (const auto exact = legacy::Single::from_bits(std::bit_cast<std::uint32_t>(r.narrowed(scale, "the map scale")))) {
            layout.map_scale = *exact;
        } else {
            r.fail("the map scale is too small");
        }
        layout.map_size_km = static_cast<int>(rts::edge::to_float(out.world_width) / 1000.0f + 0.5f);
        if (const auto roads = file.get("roads")) {
            layout.road_stretch_permille = r.integer(*roads, "stretch_permille", 1600);
            layout.road_merge_m = r.length(*roads, "merge_m", 900.0);
            layout.road_min_angle_deg = r.integer(*roads, "min_angle_deg", 35);
            layout.road_bow_permille = r.integer(*roads, "bow_permille", 70);
            layout.road_bow_max_m = r.length(*roads, "bow_max_m", 250.0);
            layout.road_min_length_m = r.length(*roads, "min_length_m", 100.0);
            layout.road_max_length_m = r.length(*roads, "max_length_m", 9000.0);
            layout.road_clearance_m = r.length(*roads, "clearance_m", 6.0);
        }
        // [low, high] as whole numbers, cut toward zero. A missing pair is refused, as any pair is.
        const auto whole_pair = [&r](const JsonValue& object, const char* key, int& low, int& high) {
            double first = 0.0, second = 0.0;
            if (!r.pair(object, key, first, second)) return;
            if (!(first > -1.0e9 && first < 1.0e9 && second > -1.0e9 && second < 1.0e9)) {
                r.fail(std::string("'") + key + "' is out of range");
                return;
            }
            low = static_cast<int>(first);
            high = static_cast<int>(second);
        };
        if (const auto settlements = file.get("settlements")) {
            layout.settlements_per_km2_milli = r.integer(*settlements, "per_km2_milli", 12);
            layout.max_settlements = r.integer(*settlements, "max", 48);
            layout.settlement_spacing_m = r.length(*settlements, "spacing_m", 1300.0);
            layout.settlement_keep_clear_m = r.length(*settlements, "keep_clear_m", 1200.0);
            layout.landmass_edge_percent = r.integer(*settlements, "landmass_edge_percent", 92);
            r.point(*settlements, "spread_x", layout.spread_min_x, layout.spread_max_x, false);
            r.point(*settlements, "spread_y", layout.spread_min_y, layout.spread_max_y, false);
            layout.count_min = 6;
            layout.count_max = 24;
            whole_pair(*settlements, "count", layout.count_min, layout.count_max);
            layout.first_generated_seed = static_cast<uint32_t>(r.integer(*settlements, "first_generated_seed", 9000));
        }
        if (const auto buildings = file.get("buildings")) {
            layout.building_keep_clear_m = r.length(*buildings, "keep_clear_m", 650.0);
            layout.corridor_keep_clear_m = r.length(*buildings, "corridor_keep_clear_m", 160.0);
            layout.support_height_limit_m = r.length(*buildings, "support_height_limit_m", 12.0);
            layout.block_radius_permille = r.integer(*buildings, "block_radius_permille", 320);
            layout.street_setback_m = r.length(*buildings, "setback_m", 10.0);
            layout.building_gap_m = r.length(*buildings, "gap_m", 16.0);
            layout.block_depth_m = r.length(*buildings, "block_depth_m", 200.0);
            layout.scale_min_permille = 820;
            layout.scale_max_permille = 1160;
            whole_pair(*buildings, "scale_permille", layout.scale_min_permille, layout.scale_max_permille);
        }
        if (const auto feeders = file.get("feeders")) {
            layout.feeder_first_id = static_cast<uint32_t>(r.integer(*feeders, "first_id", 500));
            layout.feeder_max_length_m = r.length(*feeders, "max_length_m", 5000.0);
            layout.feeder_min_length_m = r.length(*feeders, "min_length_m", 60.0);
        }
        const std::string towns_name = r.text(file, "settlements_file");
        if (!towns_name.empty()) {
            JsonValue towns;
            if (auto problem = read_json(beside(layout_name).parent_path() / towns_name, towns); !problem.empty()) return problem;
            for (const JsonValue& entry : r.list(towns, "building_types")) {
                LayoutBuildingType type;
                type.id = r.text(entry, "id");
                const auto size = entry.get("size");
                if (!size || size->type() != JsonValue::Type::Array || size->array_size() != 3) {
                    r.fail("a building size must be [x, y, z]");
                    continue;
                }
                type.size_x = r.metres(size->as_array()[0].as_number().to_double(), "size");
                type.size_y = r.metres(size->as_array()[1].as_number().to_double(), "size");
                type.size_z = r.metres(size->as_array()[2].as_number().to_double(), "size");
                type.weight = r.integer(entry, "weight", 1);
                type.zone = r.integer(entry, "zone", 1);
                type.max_per_village = r.integer(entry, "max_per_village", 0);
                type.min_village_count = r.integer(entry, "min_village_count", 0);
                layout.building_types.push_back(type);
            }
            const float spread_scale = static_cast<float>(std::min(2.0, std::max(0.5, scale)));
            for (const JsonValue& entry : r.list(towns, "clusters")) {
                LayoutCluster cluster;
                r.point(entry, "center", cluster.center_x, cluster.center_y);
                // The spread is scaled in single precision before it is rounded, as it always has been.
                double across = 0.0, down = 0.0;
                if (r.pair(entry, "spread", across, down)) {
                    cluster.spread_x = r.metres(r.narrowed(across, "spread") * spread_scale, "spread");
                    cluster.spread_y = r.metres(r.narrowed(down, "spread") * spread_scale, "spread");
                }
                cluster.count = r.integer(entry, "count", 0);
                cluster.seed = static_cast<uint32_t>(r.integer(entry, "seed", 1));
                layout.clusters.push_back(cluster);
            }
        }
    }
    return r.error;
}

} // namespace rts::content
