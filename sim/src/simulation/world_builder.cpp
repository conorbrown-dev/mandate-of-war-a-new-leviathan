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
    if (match_under_way()) return "a match is under way: stop or reset it before building another world";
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
            world_.terrain.load_from_file(scenario.terrain_path, scenario.terrain_scale);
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
        world_.summary.faction[index] = side.faction;
        world_.summary.base[index] = bases[index];
        bool placed = false;
        const ScenarioEngineerSearch& search = side.engineer_search;
        for (int ring = 0; ring <= search.rings && !placed; ++ring) {
            const int directions = ring == 0 ? 1 : 8;
            for (int step = 0; step < directions && !placed; ++step) {
                Fixed x = side.spawn_x, y = side.spawn_y;
                if (ring == 0) {
                    y += search.gate_offset_m;
                } else {
                    const Fixed distance = Fixed::from_int(ring) * search.ring_step_m;
                    x += Fixed::from_int(kSearchDirections[step][0]) * distance;
                    y += Fixed::from_int(kSearchDirections[step][1]) * distance;
                }
                if (!validate_engineer_placement(x, y)) continue;
                const int engineer = create_unit_with_type(x, y, static_cast<UnitType>(side.engineer_type), faction);
                if (engineer <= 0) return "an engineer could not be created";
                world_.summary.engineer[index] = static_cast<uint32_t>(engineer);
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
            node.x = site.x;
            node.y = site.y;
            node.amount = site.amount;
            node.max_amount = site.amount;
            node.type = kind == ScenarioSite::Kind::MATERIALS ? ResourceNode::Type::METAL : ResourceNode::Type::ENERGY;
            node.depleted = false;
            economy::add_resource_node(world_.production, site.id, node);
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
        node.id = definition.id;
        node.kind = static_cast<PowerNodeKind>(definition.kind);
        node.x = definition.x;
        node.y = definition.y;
        node.owner = definition.owner;
        node.output_mw = definition.output_mw;
        node.demand_mw = definition.demand_mw;
        if (!world_.power_grid.add_node(node)) return "a power node was refused";
    }
    for (const ScenarioPowerLine& definition : scenario.power_lines) {
        std::vector<std::array<Fixed, 2>> via;
        for (size_t index = 0; index + 1 < definition.via.size(); index += 2) {
            via.push_back({definition.via[index], definition.via[index + 1]});
        }
        if (!world_.power_grid.add_line(definition.id, definition.from, definition.to, static_cast<PowerLineKind>(definition.kind),
                                  definition.owner, via)) {
            return "a power line was refused";
        }
    }

    // 6. Ports.
    for (const ScenarioPort& port : scenario.ports) {
        if (!add_port(port.id, port.quay_x, port.quay_y, port.berth_x, port.berth_y, port.entry_x, port.entry_y, port.owner)) {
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
    world_.match_record.set_info("ai_doctrine", doctrine->key);
    world_.match_record.set_info("ai_difficulty", difficulty->key);
    begin_match(bases[0], bases[1]);
    world_.match_record.set_info("scenario", scenario.id);
    if (!scenario.victory.key_sites.empty()) {
        std::vector<EntityId> key_sites(scenario.victory.key_sites.begin(), scenario.victory.key_sites.end());
        if (!configure_key_site_victory(key_sites, scenario.victory.required,
                                        static_cast<uint32_t>(scenario.victory.hold_seconds) * mow::sim::kTicksPerSecond)) {
            return "the key-site victory rule could not be configured";
        }
    }
    set_ground_fuel_burn(scenario.ground_vehicles_burn_fuel);
    if (scenario.forces_by_transport) {
        set_forces_by_transport(true);
        for (const ScenarioRoute& route : scenario.routes) {
            if (!configure_transport_route(static_cast<FactionId>(route.faction), static_cast<GroundTransport>(route.mode),
                                           route.entry_x, route.entry_y, route.terminal_x, route.terminal_y)) {
                return "a transport route was refused";
            }
        }
    }
    if (options.ai_assault && ai_side.has_assault) {
        const ScenarioAssault& assault = ai_side.assault;
        ai_manager_->configure_assault(assault.min_x, assault.min_y, assault.max_x, assault.max_y,
                                       assault.first_wave, assault.wave_growth, assault.max_wave);
    }
    if (scenario.reinforcement_zone_radius > Fixed::zero()) {
        world_.delivery_rule = DeliveryRule{true, scenario.sides[0].faction, scenario.reinforcement_zone_radius};
    }
    world_.summary.built = true;
    return {};
}

} // namespace rts
