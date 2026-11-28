// Builds a match's initial world from a ScenarioDefinition.
//
// This is what main.gd used to do with about thirty live calls. The steps run in one
// fixed order, so entity ids and every table come out the same each time:
//   world and terrain, start, bases and engineers, starting stock, sites and depots,
//   power grid, ports, then the match itself (AI style, victory, rules, routes, assault).
// The generated layout (villages, public roads, feeders, buildings) is the step between the
// ports and the match (world_layout.cpp).
#include <string>

#include "ai/ai_doctrine.hpp"
#include "simulation/simulation.hpp"

namespace rts {

namespace {

// The eight directions of the engineer search, in the order they are tried.
constexpr int kSearchDirections[8][2] = {{-1, -1}, {-1, 0}, {-1, 1}, {0, -1}, {0, 1}, {1, -1}, {1, 0}, {1, 1}};

}  // namespace

std::string Simulation::build_world(const ScenarioDefinition& scenario, const WorldBuildOptions& options) {
    if (scenario.landmasses.size() != 2) return "a scenario needs exactly two landmasses";
    if (scenario.sides.size() != 2 || scenario.sides[0].is_ai || !scenario.sides[1].is_ai) {
        return "a scenario needs a player side followed by an AI side";
    }

    // 1. World and terrain, then a fresh match on top of them.
    configure_world_size(scenario.world_width, scenario.world_height);
    const ScenarioLandmass& west = scenario.landmasses[0];
    const ScenarioLandmass& east = scenario.landmasses[1];
    configure_theater_landmasses(west.center_x, west.center_y, west.width, west.height,
                                 east.center_x, east.center_y, east.width, east.height);
    if (!scenario.terrain_path.empty()) {
        try {
            // (The scenario's scale is still Coord. One that is not a number is no scale.)
            terrain_.load_from_file(scenario.terrain_path,
                                    is_finite(scenario.terrain_scale) ? to_fixed(scenario.terrain_scale) : Fixed::zero());
        } catch (const std::exception& problem) {
            return std::string("terrain could not be loaded: ") + problem.what();
        }
    }
    start();

    // 2. Bases, then each side's engineer on the first spot that takes a construction unit.
    EntityId bases[2] = {INVALID_ENTITY, INVALID_ENTITY};
    for (size_t index = 0; index < 2; ++index) {
        const ScenarioSide& side = scenario.sides[index];
        const auto faction = static_cast<FactionId>(side.faction);
        bases[index] = create_faction_base(faction, side.spawn_x, side.spawn_y);
        if (bases[index] == INVALID_ENTITY) return "a faction base could not be placed at its spawn";
        world_summary_.faction[index] = side.faction;
        world_summary_.base[index] = bases[index];
        bool placed = false;
        const ScenarioEngineerSearch& search = side.engineer_search;
        for (int ring = 0; ring <= search.rings && !placed; ++ring) {
            const int directions = ring == 0 ? 1 : 8;
            for (int step = 0; step < directions && !placed; ++step) {
                Coord x = side.spawn_x, y = side.spawn_y;
                if (ring == 0) {
                    y += search.gate_offset_m;
                } else {
                    const Coord distance = static_cast<Coord>(ring) * search.ring_step_m;
                    x += static_cast<Coord>(kSearchDirections[step][0]) * distance;
                    y += static_cast<Coord>(kSearchDirections[step][1]) * distance;
                }
                if (!is_finite(x) || !is_finite(y) || !validate_engineer_placement(to_fixed(x), to_fixed(y))) continue;
                const int engineer = create_unit_with_type(x, y, static_cast<UnitType>(side.engineer_type), faction);
                if (engineer <= 0) return "an engineer could not be created";
                world_summary_.engineer[index] = static_cast<uint32_t>(engineer);
                placed = true;
            }
        }
        if (!placed) return "no ground near a spawn takes a construction unit";
    }

    // 3. What each side starts with: the same for both.
    for (const ScenarioSide& side : scenario.sides) {
        set_reinforcement_resources(static_cast<FactionId>(side.faction), scenario.start_materials, scenario.start_fuel);
    }

    // 4. Materials sites, then fuel depots, each with its starting holder.
    for (const ScenarioSite::Kind kind : {ScenarioSite::Kind::MATERIALS, ScenarioSite::Kind::FUEL_DEPOT}) {
        for (const ScenarioSite& site : scenario.sites) {
            if (site.kind != kind) continue;
            ResourceNode node{};
            node.x = to_fixed(site.x);
            node.y = to_fixed(site.y);
            node.amount = to_amount(site.amount);
            node.max_amount = to_amount(site.amount);
            node.type = kind == ScenarioSite::Kind::MATERIALS ? ResourceNode::Type::METAL : ResourceNode::Type::ENERGY;
            node.depleted = false;
            production_manager_.add_resource_node(site.id, node);
            if (site.owner < 0) continue;
            const auto holder = static_cast<FactionId>(site.owner);
            const bool assigned = kind == ScenarioSite::Kind::MATERIALS ? assign_material_site(site.id, holder)
                                                                         : assign_fuel_depot(site.id, holder);
            if (!assigned) return "a site could not be given to its starting holder";
        }
    }

    // 5. Power grid: stations, junctions and loads, then the lines that join them.
    for (const ScenarioPowerNode& definition : scenario.power_nodes) {
        PowerNode node;
        if (!is_finite(definition.x) || !is_finite(definition.y)) return "a power node was refused";
        node.id = definition.id;
        node.kind = static_cast<PowerNodeKind>(definition.kind);
        node.x = to_fixed(definition.x);
        node.y = to_fixed(definition.y);
        node.owner = definition.owner;
        node.output_mw = definition.output_mw;
        node.demand_mw = definition.demand_mw;
        if (!power_grid_.add_node(node)) return "a power node was refused";
    }
    for (const ScenarioPowerLine& definition : scenario.power_lines) {
        std::vector<std::array<Fixed, 2>> via;
        for (size_t index = 0; index + 1 < definition.via.size(); index += 2) {
            if (!is_finite(definition.via[index]) || !is_finite(definition.via[index + 1])) return "a power line was refused";
            via.push_back({to_fixed(definition.via[index]), to_fixed(definition.via[index + 1])});
        }
        if (!power_grid_.add_line(definition.id, definition.from, definition.to, static_cast<PowerLineKind>(definition.kind),
                                  definition.owner, via)) {
            return "a power line was refused";
        }
    }

    // 6. Ports.
    for (const ScenarioPort& port : scenario.ports) {
        const auto all_numbers = [](const auto&... at) { return (is_finite(at) && ...); };
        if (!all_numbers(port.quay_x, port.quay_y, port.berth_x, port.berth_y, port.entry_x, port.entry_y) || !add_port(port.id, to_fixed(port.quay_x), to_fixed(port.quay_y), to_fixed(port.berth_x),
                                  to_fixed(port.berth_y), to_fixed(port.entry_x), to_fixed(port.entry_y), port.owner)) {
            return "a port was refused";
        }
    }

    // 7. The generated layout: villages, public roads, village feeders, buildings.
    if (scenario.layout.present) generate_layout(scenario);

    // 8. The match: the AI's style, the posts, the victory rule, the rules, the routes, the assault.
    const ScenarioSide& ai_side = scenario.sides[1];
    const AIDoctrine* doctrine = find_ai_doctrine(ai_side.ai_doctrine);
    const AIDifficulty* difficulty = find_ai_difficulty(ai_side.ai_difficulty);
    if (!doctrine || !difficulty) {
        doctrine = &default_ai_doctrine();
        difficulty = &default_ai_difficulty();
    }
    ai_manager_->set_doctrine(*doctrine);
    ai_manager_->set_difficulty(*difficulty);
    match_record_.set_info("ai_doctrine", doctrine->key);
    match_record_.set_info("ai_difficulty", difficulty->key);
    begin_match(bases[0], bases[1]);
    match_record_.set_info("scenario", scenario.id);
    if (!scenario.victory.key_sites.empty()) {
        std::vector<EntityId> key_sites(scenario.victory.key_sites.begin(), scenario.victory.key_sites.end());
        if (!configure_key_site_victory(key_sites, scenario.victory.required,
                                        static_cast<uint32_t>(scenario.victory.hold_seconds) * 20u)) {
            return "the key-site victory rule could not be configured";
        }
    }
    set_ground_fuel_burn(scenario.ground_vehicles_burn_fuel);
    if (scenario.forces_by_transport) {
        set_forces_by_transport(true);
        for (const ScenarioRoute& route : scenario.routes) {
            // The scenario is read in Coord; an end that is not a number is no route.
            if (!is_finite(route.entry_x) || !is_finite(route.entry_y) || !is_finite(route.terminal_x) ||
                !is_finite(route.terminal_y) ||
                !configure_transport_route(static_cast<FactionId>(route.faction), static_cast<GroundTransport>(route.mode),
                                           to_fixed(route.entry_x), to_fixed(route.entry_y),
                                           to_fixed(route.terminal_x), to_fixed(route.terminal_y))) {
                return "a transport route was refused";
            }
        }
    }
    if (options.ai_assault && ai_side.has_assault) {
        const ScenarioAssault& assault = ai_side.assault;
        ai_manager_->configure_assault(assault.min_x, assault.min_y, assault.max_x, assault.max_y,
                                       assault.first_wave, assault.wave_growth, assault.max_wave);
    }
    if (scenario.reinforcement_zone_radius > 0 && is_finite(scenario.reinforcement_zone_radius)) {
        delivery_rule_ = DeliveryRule{true, scenario.sides[0].faction, to_fixed(scenario.reinforcement_zone_radius)};
    }
    world_summary_.built = true;
    return {};
}

} // namespace rts
