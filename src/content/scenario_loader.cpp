#include "content/scenario_loader.hpp"

#include <cmath>
#include <deque>
#include <filesystem>
#include <functional>

#include "data/json_parser.hpp"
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

    double number(const JsonValue& object, const char* key, double fallback) {
        const auto value = object.get(key);
        if (!value) return fallback;
        if (value->type() != JsonValue::Type::Number) { fail(std::string("'") + key + "' must be a number"); return fallback; }
        return value->as_number();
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
    // [x, y], scaled.
    bool point(const JsonValue& object, const char* key, Coord& x, Coord& y, bool scaled = true) {
        const auto value = object.get(key);
        if (!value || value->type() != JsonValue::Type::Array || value->array_size() != 2) {
            fail(std::string("'") + key + "' must be a pair [x, y]");
            return false;
        }
        const auto& pair = value->as_array();
        if (pair[0].type() != JsonValue::Type::Number || pair[1].type() != JsonValue::Type::Number) {
            fail(std::string("'") + key + "' must hold numbers");
            return false;
        }
        const double factor = scaled ? scale : 1.0;
        x = static_cast<Coord>(pair[0].as_number() * factor);
        y = static_cast<Coord>(pair[1].as_number() * factor);
        return true;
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
    out.terrain_scale = static_cast<Coord>(r.number(*theater, "terrain_scale", 1.0) * scale);

    if (const auto economy = root.get("economy")) {
        if (const auto start = economy->get("start")) {
            out.start_materials = static_cast<Coord>(r.number(*start, "materials", 0.0));
            out.start_fuel = static_cast<Coord>(r.number(*start, "fuel", 0.0));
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
            side.engineer_search.gate_offset_m = static_cast<Coord>(r.number(*engineer, "gate_offset_m", 31.0));
            side.engineer_search.ring_step_m = static_cast<Coord>(r.number(*engineer, "ring_step_m", 500.0));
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
                    side.assault.min_x = static_cast<Coord>(box[0].as_number() * scale);
                    side.assault.min_y = static_cast<Coord>(box[1].as_number() * scale);
                    side.assault.max_x = static_cast<Coord>(box[2].as_number() * scale);
                    side.assault.max_y = static_cast<Coord>(box[3].as_number() * scale);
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
        for (const JsonValue& id : r.list(*victory, "key_sites")) out.victory.key_sites.push_back(static_cast<uint32_t>(id.as_number()));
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
            site.amount = static_cast<Coord>(r.number(entry, "amount", 0.0));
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
            node.output_mw = static_cast<Coord>(r.number(entry, "output_mw", 0.0));
            node.demand_mw = static_cast<Coord>(r.number(entry, "demand_mw", 0.0));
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
                line.via.push_back(static_cast<Coord>(bend.as_array()[0].as_number() * scale));
                line.via.push_back(static_cast<Coord>(bend.as_array()[1].as_number() * scale));
            }
            out.power_lines.push_back(line);
        }
    }
    return r.error;
}

} // namespace rts::content
