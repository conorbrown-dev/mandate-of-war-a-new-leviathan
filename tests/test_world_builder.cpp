#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <vector>

#include "content/file_host_io.hpp"
#include "content/scenario_loader.hpp"
#include "content/json/json_parser.hpp"
#include "util/host_io.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

constexpr const char* kScenario = "data/scenarios/broken_strait/scenario.json";
const std::string kGodotScenarios = "godot/project/scenarios/";

data::JsonValue read(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    auto parsed = data::JsonParser::parse(text.str());
    if (!parsed) throw std::runtime_error("cannot read " + path);
    return *parsed;
}
float f(const data::JsonValue& v) { return static_cast<float>(v.as_number().to_double()); }
float pt(const data::JsonValue& pair, size_t i) { return f(pair.as_array()[i]); }
// A copy of a list inside a value: iterating get(...)->as_array() directly would loop over a temporary.
std::vector<data::JsonValue> arr(const data::JsonValue& v, const char* key) { return v.get(key)->as_array(); }

// Today's start of Broken Strait, as main.gd makes it: the same calls, in the same order,
// from the old scenario files and its own constants. Kept here as the reference the
// content-driven builder must reproduce exactly.
void the_old_way(Simulation& s) {
    const auto src = read(kGodotScenarios + "commander_start_skirmish.json");
    const auto theater = *src.get("theater");
    test_access(s).configure_world_size(fx(f(*theater.get("width"))), fx(f(*theater.get("height"))));
    const auto lands = arr(theater, "landmasses");
    const auto cx = [&](size_t i, const char* k, size_t j) { return pt(*lands[i].get(k), j); };
    test_access(s).configure_theater_landmasses(fx(cx(0, "center", 0)), fx(cx(0, "center", 1)), fx(cx(0, "size", 0)), fx(cx(0, "size", 1)),
                                   fx(cx(1, "center", 0)), fx(cx(1, "center", 1)), fx(cx(1, "size", 0)), fx(cx(1, "size", 1)));
    test_access(s).terrain().load_from_file(kGodotScenarios + "terrain.json", rts::Fixed::one());
    s.start();
    // _setup_economy_for_player_1: overwritten again when the first base takes entity id 1.
    Storage early{};
    early.tactical.materials = {Amount::zero(), Amount::from_int(5000), Amount::zero()};
    early.tactical.fuel = {Amount::zero(), Amount::from_int(5000)};
    test_access(s).production_manager().add_storage(1, early);
    ProductionLine early_line{};
    early_line.storage_id = 1; early_line.build_speed_metal = Amount::from_int(100); early_line.build_speed_energy = Amount::from_int(100); early_line.max_jobs = 5;
    test_access(s).production_manager().add_production_line(1, early_line);

    EntityId bases[2] = {};
    WorldSummary summary;
    const char* sides[2] = {"player", "ai"};
    for (int index = 0; index < 2; ++index) {
        const auto side = *src.get(sides[index]);
        const auto faction = static_cast<FactionId>(static_cast<int>(side.get("faction_id")->as_number().to_double()));
        const auto spawn = *side.get("spawn");
        const float sx = pt(spawn, 0), sy = pt(spawn, 1);
        bases[index] = test_access(s).create_faction_base(faction, fx(sx), fx(sy));
        summary.faction[index] = static_cast<int>(faction);
        summary.base[index] = bases[index];
        // _find_engineer_spawn
        std::vector<std::pair<float, float>> offsets{{0.0f, 42.0f * 0.5f + 10.0f}};
        const int dirs[8][2] = {{-1, -1}, {-1, 0}, {-1, 1}, {0, -1}, {0, 1}, {1, -1}, {1, 0}, {1, 1}};
        for (int radius = 1; radius < 9; ++radius)
            for (const auto& d : dirs) offsets.push_back({d[0] * radius * 500.0f, d[1] * radius * 500.0f});
        for (const auto& [ox, oy] : offsets) {
            if (!s.validate_engineer_placement(fx(sx + ox), fx(sy + oy))) continue;
            summary.engineer[index] = static_cast<uint32_t>(test_access(s).create_unit_with_type(fx(sx + ox), fx(sy + oy), UnitType::INDUSTRIAL_ENGINEERING, faction));
            break;
        }
    }
    for (const char* name : {"player", "ai"}) {
        const auto faction = static_cast<FactionId>(static_cast<int>(src.get(name)->get("faction_id")->as_number().to_double()));
        test_access(s).set_reinforcement_resources(faction, fx_amount(5000.0f), fx_amount(5000.0f));
    }
    // _spawn_material_sites
    struct Site { uint32_t id; float x, y; int owner; };
    for (const Site& site : {Site{900, -10500, -3500, -1}, Site{901, -15500, 4000, -1}, Site{902, -17500, -8500, 1}, Site{903, -12500, -9500, 1}}) {
        ResourceNode node{fx(site.x), fx(site.y), Amount::from_int(50000), Amount::from_int(50000), ResourceNode::Type::METAL, false};
        test_access(s).production_manager().add_resource_node(site.id, node);
        if (site.owner >= 0) test_access(s).assign_material_site(site.id, static_cast<FactionId>(site.owner));
    }
    // _spawn_fuel_depots
    for (const auto& d : arr(read(kGodotScenarios + "fuel_depots.json"), "depots")) {
        const auto position = *d.get("position");
        const float stock = f(*d.get("stock"));
        const auto id = static_cast<uint32_t>(d.get("id")->as_number().to_double());
        test_access(s).production_manager().add_resource_node(id, ResourceNode{fx(pt(position, 0)), fx(pt(position, 1)), fx_amount(stock), fx_amount(stock), ResourceNode::Type::ENERGY, false});
        const int owner = d.get("owner") ? static_cast<int>(d.get("owner")->as_number().to_double()) : -1;
        if (owner >= 0) test_access(s).assign_fuel_depot(id, static_cast<FactionId>(owner));
    }
    // _spawn_power_grid
    const auto grid = read(kGodotScenarios + "power_grid.json");
    for (const auto& n : arr(grid, "nodes")) {
        PowerNode node;
        node.id = static_cast<uint32_t>(n.get("id")->as_number().to_double());
        const std::string kind = n.get("kind")->as_string();
        node.kind = kind == "station" ? PowerNodeKind::STATION : kind == "load" ? PowerNodeKind::LOAD : PowerNodeKind::JUNCTION;
        node.x = fx(pt(*n.get("position"), 0)); node.y = fx(pt(*n.get("position"), 1));
        node.owner = n.get("owner") ? static_cast<int>(n.get("owner")->as_number().to_double()) : -1;
        node.output_mw = fx_amount(n.get("output_mw") ? f(*n.get("output_mw")) : 0.0f);
        node.demand_mw = fx_amount(n.get("demand_mw") ? f(*n.get("demand_mw")) : 0.0f);
        test_access(s).power_grid().add_node(node);
    }
    for (const auto& l : arr(grid, "lines")) {
        std::vector<std::array<Fixed, 2>> via;
        if (l.get("via")) for (const auto& b : arr(l, "via")) via.push_back({fx(pt(b, 0)), fx(pt(b, 1))});
        const int owner = l.get("owner") ? static_cast<int>(l.get("owner")->as_number().to_double()) : -1;
        test_access(s).power_grid().add_line(static_cast<uint32_t>(l.get("id")->as_number().to_double()), static_cast<uint32_t>(l.get("from")->as_number().to_double()),
                                static_cast<uint32_t>(l.get("to")->as_number().to_double()),
                                l.get("kind")->as_string() == "steel" ? PowerLineKind::STEEL : PowerLineKind::WOOD, owner, via);
    }
    // _spawn_ports
    for (const auto& p : arr(src, "ports")) {
        const auto place = [&](const char* name, int axis) { return fx(pt(*p.get(name), axis)); };
        test_access(s).add_port(static_cast<uint32_t>(p.get("id")->as_number().to_double()), place("quay", 0), place("quay", 1),
                   place("berth", 0), place("berth", 1), place("entry", 0), place("entry", 1),
                   static_cast<int>(p.get("owner")->as_number().to_double()));
    }
    summary.built = true;
    test_access(s).record_world_summary(summary);
    test_access(s).set_delivery_rule(DeliveryRule{true, summary.faction[0], fx(1200.0f)});  // main.gd opened the delivery when an airfield stood
    // _begin_battle
    test_access(s).ai_manager().set_doctrine(*find_ai_doctrine("balanced"));
    test_access(s).ai_manager().set_difficulty(*find_ai_difficulty("normal"));
    test_access(s).begin_match(bases[0], bases[1]);
    const auto victory = *src.get("victory");
    std::vector<EntityId> key_sites;
    for (const auto& id : arr(victory, "key_sites")) key_sites.push_back(static_cast<EntityId>(id.as_number().to_double()));
    test_access(s).configure_key_site_victory(key_sites, static_cast<int>(victory.get("required")->as_number().to_double()),
                                 static_cast<uint32_t>(victory.get("hold_seconds")->as_number().to_double()) * 20u);
    test_access(s).set_ground_fuel_burn(true);
    test_access(s).set_forces_by_transport(true);
    for (const auto& side : arr(src, "transport_routes")) {
        const auto faction = static_cast<FactionId>(static_cast<int>(side.get("faction_id")->as_number().to_double()));
        for (const char* mode : {"road", "rail"}) {
            const auto route = *side.get(mode);
            test_access(s).configure_transport_route(faction, std::string(mode) == "road" ? Simulation::GroundTransport::ROAD : Simulation::GroundTransport::RAIL,
                                        fx(pt(*route.get("entry"), 0)), fx(pt(*route.get("entry"), 1)),
                                        fx(pt(*route.get("terminal"), 0)), fx(pt(*route.get("terminal"), 1)));
        }
    }
    const auto area = arr(*src.get("ai")->get("assault"), "search_area");
    test_access(s).ai_manager().configure_assault(fx(f(area[0])), fx(f(area[1])), fx(f(area[2])), fx(f(area[3])), 6, 4, 24);
}

ScenarioDefinition load(double scale = 1.0, bool with_layout = true) {
    content::install_file_host_io();
    ScenarioDefinition definition;
    const std::string problem = content::load_scenario(kScenario, definition, scale);
    check(problem.empty(), problem.c_str());
    // The equivalence tests compare the world main.gd builds before its generated layout.
    if (!with_layout) definition.layout.present = false;
    return definition;
}
}  // namespace

TEST(the_scenario_files_load_into_definition_structs) {
    const auto definition = load();
    check(definition.layout.present && definition.layout.building_types.size() == 7 && definition.layout.clusters.size() == 4,
          "the layout data loads with it");
    check(definition.id == "broken_strait" && definition.landmasses.size() == 2 && definition.sides.size() == 2, "sides and landmasses");
    check(!definition.sides[0].is_ai && definition.sides[1].is_ai && definition.sides[1].has_assault, "the player first, then the AI with its assault");
    check(definition.sites.size() == 10 && definition.power_nodes.size() == 12 && definition.power_lines.size() == 10, "sites and grid");
    check(definition.ports.size() == 5 && definition.routes.size() == 4 && definition.victory.key_sites.size() == 3, "ports, routes, victory");
    check(definition.start_materials == Amount::from_int(5000) && definition.forces_by_transport && definition.ground_vehicles_burn_fuel, "economy and rules");
}

TEST(a_map_scale_multiplies_every_position_and_size) {
    const auto base = load(1.0), half = load(0.5);
    const auto halved = [](Fixed value) { return value / Fixed::from_int(2); };
    check(half.world_width == halved(base.world_width) && half.sides[0].spawn_x == halved(base.sides[0].spawn_x), "world and spawns");
    check(half.sites[0].x == halved(base.sites[0].x) && half.ports[0].quay_y == halved(base.ports[0].quay_y), "sites and ports");
    check(half.power_nodes[0].x == halved(base.power_nodes[0].x) && half.routes[0].entry_x == halved(base.routes[0].entry_x), "grid and routes");
    check(half.sites[0].amount == base.sites[0].amount, "amounts do not scale");
    check(half.terrain_scale == fx(0.5f), "the heights follow the scale");
}

TEST(a_bad_scenario_is_refused_with_a_reason) {
    content::install_file_host_io();
    ScenarioDefinition definition;
    check(!content::load_scenario("data/scenarios/does_not_exist/scenario.json", definition).empty(), "a missing file");
    check(!content::load_scenario(kScenario, definition, 0.0).empty(), "a zero scale");
    ScenarioDefinition two_sides = load();
    two_sides.sides.pop_back();
    Simulation s;
    check(!s.build_world(two_sides).empty(), "a scenario with one side cannot be built");
    ScenarioDefinition no_land = load();
    no_land.landmasses.clear();
    Simulation t;
    check(!t.build_world(no_land).empty(), "a scenario without its landmasses cannot be built");
}

// The game's files with one piece of text changed in one of them, for as long as this lives.
namespace {
class EditedFiles : public HostIo {
public:
    EditedFiles(std::string file, std::string from, std::string to)
        : file_(std::move(file)), from_(std::move(from)), to_(std::move(to)) {
        content::install_file_host_io();
        files_ = &host_io();
        set_host_io(this);
    }
    ~EditedFiles() override { set_host_io(files_); }
    std::optional<std::string> read_text(const std::string& path) override {
        auto text = files_->read_text(path);
        if (text && path.size() >= file_.size() && path.compare(path.size() - file_.size(), file_.size(), file_) == 0) {
            const size_t at = text->find(from_);
            if (at != std::string::npos) {
                text->replace(at, from_.size(), to_);
                ++edits;
            }
        }
        return text;
    }
    bool write_text(const std::string& path, const std::string& text) override { return files_->write_text(path, text); }
    std::string data_path(const std::string& filename) override { return files_->data_path(filename); }
    void log(const std::string& message) override { files_->log(message); }
    int edits = 0;

private:
    HostIo* files_ = nullptr;
    std::string file_, from_, to_;
};
}  // namespace

// A position that is not a number must stop the match from starting: turned into Fixed it would
// become a real place (the edge of the number range, or the middle of the map). A definition cannot
// hold one, so the reader of the scenario files refuses it.
TEST(a_scenario_with_a_number_that_is_no_place_on_any_map_is_refused) {
    struct Edit { const char* file; const char* from; const char* to; };
    const Edit edits[] = {
        {"scenario.json", "\"size\": [40000, 40000]", "\"size\": [1e39, 40000]"},
        {"scenario.json", "\"spawn\": [-12500, 0]", "\"spawn\": [-12500, -1e39]"},
        {"scenario.json", "\"terrain_scale\": 1.0", "\"terrain_scale\": 1e39"},
        {"scenario.json", "\"zone_radius\": 1200", "\"zone_radius\": 1e300"},
        {"scenario.json", "\"berth\": [-5300, 11000]", "\"berth\": [1e20, 11000]"},
        {"scenario.json", "\"terminal\": [-12150, 650]", "\"terminal\": [-12150, 1e39]"},
        {"scenario.json", "-19500, -19000, -5500, 19000", "-19500, -19000, 1e39, 19000"},
        {"sites.json", "\"position\": [", "\"position\": [1e39, 0], \"was\": ["},
        {"layout.json", "\"max_length_m\": 9000", "\"max_length_m\": 1e39"},
        {"layout.json", "\"spread_x\": [220, 650]", "\"spread_x\": [220, 1e39]"},
        {"settlements.json", "\"spread\": [", "\"spread\": [1e39, 1], \"was\": ["},
        {"power_grid.json", "\"position\": [", "\"position\": [0, 1e39], \"was\": ["},
        {"power_grid.json", "\"via\": [[-12125, 650]]", "\"via\": [[-12125, 1e39]]"},
        // (A number too large even to be parsed leaves the file unread.)
        {"scenario.json", "\"spawn\": [-12500, 0]", "\"spawn\": [-12500, 1e999]"},
    };
    for (const Edit& edit : edits) {
        EditedFiles files(edit.file, edit.from, edit.to);
        ScenarioDefinition definition;
        const std::string problem = content::load_scenario(kScenario, definition);
        check(files.edits > 0, (std::string("the text to change is in the file: ") + edit.from).c_str());
        check(!problem.empty(), (std::string("refused: ") + edit.file + " " + edit.to).c_str());
    }
    ScenarioDefinition definition;
    content::install_file_host_io();
    check(!content::load_scenario(kScenario, definition, 1.0e30).empty(), "a scale that puts every place off any map");
    check(!content::load_scenario(kScenario, definition, std::numeric_limits<double>::infinity()).empty() &&
              !content::load_scenario(kScenario, definition, std::numeric_limits<double>::quiet_NaN()).empty(),
          "a scale that is not a number");
    check(content::load_scenario(kScenario, definition).empty(), "and unchanged it loads");
}

TEST(the_content_built_world_is_the_world_main_gd_used_to_build) {
    Simulation old_way, from_content;
    content::install_file_host_io();
    the_old_way(old_way);
    const std::string problem = from_content.build_world(load(1.0, false));
    check(problem.empty(), problem.c_str());
    check(old_way.entity_count() == from_content.entity_count(), "the same number of entities");
    check(old_way.full_state_hash() == from_content.full_state_hash(), "the same world, byte for byte, at tick 0");
}

TEST(both_worlds_play_out_identically_with_the_ai_running) {
    Simulation old_way, from_content;
    content::install_file_host_io();
    the_old_way(old_way);
    check(from_content.build_world(load(1.0, false)).empty(), "built");
    for (int tick = 1; tick <= 600; ++tick) {
        old_way.step();
        from_content.step();
        if (tick % 50 == 0) check(old_way.full_state_hash() == from_content.full_state_hash(), "the two matches stay identical every 50 ticks");
    }
    check(old_way.full_state_hash() != Simulation().full_state_hash(), "(and the match really ran)");
}

TEST(the_delivery_opens_by_itself_when_the_players_first_airfield_stands) {
    Simulation s;
    content::install_file_host_io();
    check(s.build_world(load(1.0, false)).empty(), "built");
    check(s.delivery_rule().enabled && s.delivery_rule().faction == 0 && s.delivery_rule().radius == fx(1200.0f),
          "the scenario's rule is in the world");
    s.step();
    check(s.reinforcement_delivery().state() == ReinforcementDeliveryState::REJECTED &&
              s.reinforcement_delivery().reason() == "AIRFIELD REQUIRED FOR REINFORCEMENTS",
          "without an airfield the delivery says one is required");
    test_access(s).territorial_control_manager().add_installation(fx(-12500.0f), fx(0.0f), InstallationType::AIRFIELD, static_cast<FactionId>(0));
    s.step();
    check(s.reinforcement_delivery().state() == ReinforcementDeliveryState::SELECTED &&
              s.reinforcement_delivery().zone_radius() == fx(1200.0f) && s.reinforcement_delivery().owner() == static_cast<FactionId>(0),
          "one tick after the airfield stands, the delivery is open and anchored to it");
    // Left alone once open: a delivery under way is not cancelled by the next tick.
    test_access(s).set_reinforcement_resources(static_cast<FactionId>(0), fx_amount(600.0f), fx_amount(400.0f));
    check(test_access(s).request_reinforcement_delivery(static_cast<FactionId>(0)), "a funded request is accepted");
    for (int tick = 0; tick < 3; ++tick) s.step();
    check(s.reinforcement_delivery().state() == ReinforcementDeliveryState::INCOMING, "and stays under way");
    Simulation no_rule;
    ScenarioDefinition none = load(1.0, false);
    none.reinforcement_zone_radius = Fixed::zero();
    check(no_rule.build_world(none).empty() && !no_rule.delivery_rule().enabled, "a scenario without a radius has no rule");
    no_rule.step();
    check(no_rule.reinforcement_delivery().state() == ReinforcementDeliveryState::INACTIVE, "and the delivery stays inactive");
}

TEST(holding_the_ai_assault_back_is_a_choice_of_the_one_who_starts_the_match) {
    Simulation held, free_running;
    content::install_file_host_io();
    WorldBuildOptions hold;
    hold.ai_assault = false;
    check(held.build_world(load(1.0, false), hold).empty() && free_running.build_world(load(1.0, false)).empty(), "both built");
    check(held.full_state_hash() != free_running.full_state_hash(), "without the assault plan the AI's memory differs");
}

