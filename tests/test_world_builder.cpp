#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <vector>

#include "content/file_host_io.hpp"
#include "content/scenario_loader.hpp"
#include "data/json_parser.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"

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
float f(const data::JsonValue& v) { return static_cast<float>(v.as_number()); }
float pt(const data::JsonValue& pair, size_t i) { return f(pair.as_array()[i]); }
// A copy of a list inside a value: iterating get(...)->as_array() directly would loop over a temporary.
std::vector<data::JsonValue> arr(const data::JsonValue& v, const char* key) { return v.get(key)->as_array(); }

// Today's start of Broken Strait, as main.gd makes it: the same calls, in the same order,
// from the old scenario files and its own constants. Kept here as the reference the
// content-driven builder must reproduce exactly.
void the_old_way(Simulation& s) {
    const auto src = read(kGodotScenarios + "commander_start_skirmish.json");
    const auto theater = *src.get("theater");
    s.configure_world_size(f(*theater.get("width")), f(*theater.get("height")));
    const auto lands = arr(theater, "landmasses");
    const auto cx = [&](size_t i, const char* k, size_t j) { return pt(*lands[i].get(k), j); };
    s.configure_theater_landmasses(cx(0, "center", 0), cx(0, "center", 1), cx(0, "size", 0), cx(0, "size", 1),
                                   cx(1, "center", 0), cx(1, "center", 1), cx(1, "size", 0), cx(1, "size", 1));
    s.terrain().load_from_file(kGodotScenarios + "terrain.json", rts::Fixed::one());
    s.start();
    // _setup_economy_for_player_1: overwritten again when the first base takes entity id 1.
    Storage early{};
    early.tactical.materials = {Amount::zero(), Amount::from_int(5000), Amount::zero()};
    early.tactical.fuel = {Amount::zero(), Amount::from_int(5000)};
    s.production_manager().add_storage(1, early);
    ProductionLine early_line{};
    early_line.storage_id = 1; early_line.build_speed_metal = Amount::from_int(100); early_line.build_speed_energy = Amount::from_int(100); early_line.max_jobs = 5;
    s.production_manager().add_production_line(1, early_line);

    EntityId bases[2] = {};
    WorldSummary summary;
    const char* sides[2] = {"player", "ai"};
    for (int index = 0; index < 2; ++index) {
        const auto side = *src.get(sides[index]);
        const auto faction = static_cast<FactionId>(static_cast<int>(side.get("faction_id")->as_number()));
        const auto spawn = *side.get("spawn");
        const float sx = pt(spawn, 0), sy = pt(spawn, 1);
        bases[index] = s.create_faction_base(faction, sx, sy);
        summary.faction[index] = static_cast<int>(faction);
        summary.base[index] = bases[index];
        // _find_engineer_spawn
        std::vector<std::pair<float, float>> offsets{{0.0f, 42.0f * 0.5f + 10.0f}};
        const int dirs[8][2] = {{-1, -1}, {-1, 0}, {-1, 1}, {0, -1}, {0, 1}, {1, -1}, {1, 0}, {1, 1}};
        for (int radius = 1; radius < 9; ++radius)
            for (const auto& d : dirs) offsets.push_back({d[0] * radius * 500.0f, d[1] * radius * 500.0f});
        for (const auto& [ox, oy] : offsets) {
            if (!s.validate_engineer_placement(rts::to_fixed(sx + ox), rts::to_fixed(sy + oy))) continue;
            summary.engineer[index] = static_cast<uint32_t>(s.create_unit_with_type(sx + ox, sy + oy, UnitType::INDUSTRIAL_ENGINEERING, faction));
            break;
        }
    }
    for (const char* name : {"player", "ai"}) {
        const auto faction = static_cast<FactionId>(static_cast<int>(src.get(name)->get("faction_id")->as_number()));
        s.set_reinforcement_resources(faction, rts::to_amount(5000.0f), rts::to_amount(5000.0f));
    }
    // _spawn_material_sites
    struct Site { uint32_t id; float x, y; int owner; };
    for (const Site& site : {Site{900, -10500, -3500, -1}, Site{901, -15500, 4000, -1}, Site{902, -17500, -8500, 1}, Site{903, -12500, -9500, 1}}) {
        ResourceNode node{to_fixed(site.x), to_fixed(site.y), Amount::from_int(50000), Amount::from_int(50000), ResourceNode::Type::METAL, false};
        s.production_manager().add_resource_node(site.id, node);
        if (site.owner >= 0) s.assign_material_site(site.id, static_cast<FactionId>(site.owner));
    }
    // _spawn_fuel_depots
    for (const auto& d : arr(read(kGodotScenarios + "fuel_depots.json"), "depots")) {
        const auto position = *d.get("position");
        const float stock = f(*d.get("stock"));
        const auto id = static_cast<uint32_t>(d.get("id")->as_number());
        s.production_manager().add_resource_node(id, ResourceNode{to_fixed(pt(position, 0)), to_fixed(pt(position, 1)), to_amount(stock), to_amount(stock), ResourceNode::Type::ENERGY, false});
        const int owner = d.get("owner") ? static_cast<int>(d.get("owner")->as_number()) : -1;
        if (owner >= 0) s.assign_fuel_depot(id, static_cast<FactionId>(owner));
    }
    // _spawn_power_grid
    const auto grid = read(kGodotScenarios + "power_grid.json");
    for (const auto& n : arr(grid, "nodes")) {
        PowerNode node;
        node.id = static_cast<uint32_t>(n.get("id")->as_number());
        const std::string kind = n.get("kind")->as_string();
        node.kind = kind == "station" ? PowerNodeKind::STATION : kind == "load" ? PowerNodeKind::LOAD : PowerNodeKind::JUNCTION;
        node.x = to_fixed(pt(*n.get("position"), 0)); node.y = to_fixed(pt(*n.get("position"), 1));
        node.owner = n.get("owner") ? static_cast<int>(n.get("owner")->as_number()) : -1;
        node.output_mw = to_amount(n.get("output_mw") ? f(*n.get("output_mw")) : 0.0f);
        node.demand_mw = to_amount(n.get("demand_mw") ? f(*n.get("demand_mw")) : 0.0f);
        s.power_grid().add_node(node);
    }
    for (const auto& l : arr(grid, "lines")) {
        std::vector<std::array<Fixed, 2>> via;
        if (l.get("via")) for (const auto& b : arr(l, "via")) via.push_back({to_fixed(pt(b, 0)), to_fixed(pt(b, 1))});
        const int owner = l.get("owner") ? static_cast<int>(l.get("owner")->as_number()) : -1;
        s.power_grid().add_line(static_cast<uint32_t>(l.get("id")->as_number()), static_cast<uint32_t>(l.get("from")->as_number()),
                                static_cast<uint32_t>(l.get("to")->as_number()),
                                l.get("kind")->as_string() == "steel" ? PowerLineKind::STEEL : PowerLineKind::WOOD, owner, via);
    }
    // _spawn_ports
    for (const auto& p : arr(src, "ports")) {
        const auto place = [&](const char* name, int axis) { return to_fixed(pt(*p.get(name), axis)); };
        s.add_port(static_cast<uint32_t>(p.get("id")->as_number()), place("quay", 0), place("quay", 1),
                   place("berth", 0), place("berth", 1), place("entry", 0), place("entry", 1),
                   static_cast<int>(p.get("owner")->as_number()));
    }
    summary.built = true;
    s.record_world_summary(summary);
    s.set_delivery_rule(DeliveryRule{true, summary.faction[0], to_fixed(1200.0f)});  // main.gd opened the delivery when an airfield stood
    // _begin_battle
    s.ai_manager().set_doctrine(*find_ai_doctrine("balanced"));
    s.ai_manager().set_difficulty(*find_ai_difficulty("normal"));
    s.begin_match(bases[0], bases[1]);
    const auto victory = *src.get("victory");
    std::vector<EntityId> key_sites;
    for (const auto& id : arr(victory, "key_sites")) key_sites.push_back(static_cast<EntityId>(id.as_number()));
    s.configure_key_site_victory(key_sites, static_cast<int>(victory.get("required")->as_number()),
                                 static_cast<uint32_t>(victory.get("hold_seconds")->as_number()) * 20u);
    s.set_ground_fuel_burn(true);
    s.set_forces_by_transport(true);
    for (const auto& side : arr(src, "transport_routes")) {
        const auto faction = static_cast<FactionId>(static_cast<int>(side.get("faction_id")->as_number()));
        for (const char* mode : {"road", "rail"}) {
            const auto route = *side.get(mode);
            s.configure_transport_route(faction, std::string(mode) == "road" ? Simulation::GroundTransport::ROAD : Simulation::GroundTransport::RAIL,
                                        to_fixed(pt(*route.get("entry"), 0)), to_fixed(pt(*route.get("entry"), 1)),
                                        to_fixed(pt(*route.get("terminal"), 0)), to_fixed(pt(*route.get("terminal"), 1)));
        }
    }
    const auto area = arr(*src.get("ai")->get("assault"), "search_area");
    s.ai_manager().configure_assault(f(area[0]), f(area[1]), f(area[2]), f(area[3]), 6, 4, 24);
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
    check(half.world_width == base.world_width * 0.5f && half.sides[0].spawn_x == base.sides[0].spawn_x * 0.5f, "world and spawns");
    check(half.sites[0].x == base.sites[0].x * 0.5f && half.ports[0].quay_y == base.ports[0].quay_y * 0.5f, "sites and ports");
    check(half.power_nodes[0].x == base.power_nodes[0].x * 0.5f && half.routes[0].entry_x == base.routes[0].entry_x * 0.5f, "grid and routes");
    check(half.sites[0].amount == base.sites[0].amount, "amounts do not scale");
    check(half.terrain_scale == 0.5f, "the heights follow the scale");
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

// A position that is not a number must stop the build: turned into Fixed it would become a real
// place (the edge of the number range, or the middle of the map).
TEST(a_scenario_with_a_power_port_or_route_position_that_is_not_a_number_is_refused) {
    const float bad[] = {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()};
    for (const float value : bad) {
        const auto refused = [](const ScenarioDefinition& definition) {
            Simulation s;
            return s.build_world(definition);
        };
        ScenarioDefinition node = load(1.0, false);
        node.power_nodes.at(0).y = value;
        check(refused(node) == "a power node was refused", "a power node");
        ScenarioDefinition line = load(1.0, false);
        line.power_lines.at(1).via.at(0) = value;
        check(refused(line) == "a power line was refused", "a bend in a power line");
        ScenarioDefinition port = load(1.0, false);
        port.ports.at(0).berth_x = value;
        check(refused(port) == "a port was refused", "a port");
        ScenarioDefinition route = load(1.0, false);
        route.routes.at(0).terminal_y = value;
        check(refused(route) == "a transport route was refused", "a transport route");
    }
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
    check(s.delivery_rule().enabled && s.delivery_rule().faction == 0 && s.delivery_rule().radius == to_fixed(1200.0f),
          "the scenario's rule is in the world");
    s.step();
    check(s.reinforcement_delivery().state() == ReinforcementDeliveryState::REJECTED &&
              s.reinforcement_delivery().reason() == "AIRFIELD REQUIRED FOR REINFORCEMENTS",
          "without an airfield the delivery says one is required");
    s.territorial_control_manager().add_installation(to_fixed(-12500.0f), to_fixed(0.0f), InstallationType::AIRFIELD, static_cast<FactionId>(0));
    s.step();
    check(s.reinforcement_delivery().state() == ReinforcementDeliveryState::SELECTED &&
              s.reinforcement_delivery().zone_radius() == to_fixed(1200.0f) && s.reinforcement_delivery().owner() == static_cast<FactionId>(0),
          "one tick after the airfield stands, the delivery is open and anchored to it");
    // Left alone once open: a delivery under way is not cancelled by the next tick.
    s.set_reinforcement_resources(static_cast<FactionId>(0), rts::to_amount(600.0f), rts::to_amount(400.0f));
    check(s.request_reinforcement_delivery(static_cast<FactionId>(0)), "a funded request is accepted");
    for (int tick = 0; tick < 3; ++tick) s.step();
    check(s.reinforcement_delivery().state() == ReinforcementDeliveryState::INCOMING, "and stays under way");
    Simulation no_rule;
    ScenarioDefinition none = load(1.0, false);
    none.reinforcement_zone_radius = 0;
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

