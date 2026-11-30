// A Simulation that has already run a match must start the next one clean: given the same set-up and
// the same commands it hashes as a new one does, on every tick.
//
// The set-up here is the game's own (content::start_world, the Broken Strait scenario), which gives
// everything set-up provides before start() is called: the theatre, the terrain and the navigation
// grids. Every resource of the world (simulation/world.hpp) is spoiled, one at a time, with what a
// match could have left in it; a resource added to the list fails here until there is a way to
// spoil it.
//
// What a host sets for good, and start() therefore keeps: the unit cap override
// (set_unit_cap_per_player), the network port, and the presentation event numbers, which only go up.
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "content/match_replay.hpp"
#include "mow/sim/bytes.hpp"
#include "support/territory_rig.hpp"
#include "simulation/simulation.hpp"
#include "simulation/world_setup.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

namespace rts {
struct WorldReuseProbe {
    static MatchWorld& world(Simulation& simulation) { return simulation.world_; }
};
}  // namespace rts

using namespace rts;

namespace {

ReplaySetup strait() {
    ReplaySetup setup;
    setup.scenario_id = "broken_strait";
    setup.map_size_km = 5;
    return setup;
}

void set_up(Simulation& simulation) {
    const std::string problem = content::start_world(simulation, strait());
    if (!problem.empty()) throw std::runtime_error("the world was not built: " + problem);
}

std::vector<uint8_t> saved(const Simulation& simulation) {
    mow::sim::ByteWriter out;
    simulation.write_full_state(out);
    return out.data();
}

using Spoil = std::function<void(MatchWorld&)>;

// What a finished match could have left in each resource.
std::map<std::string, Spoil> spoils() {
    const FactionId east = FactionId::MASS_WARFARE;
    return {
        {"run", [east](MatchWorld& w) {
             w.run.tick = 900;
             w.run.ai_enabled = false;
             w.run.intelligence_tracking = true;
             w.run.intelligence_observer = east;
             w.run.command_position_scale = 7;
         }},
        {"theater", [](MatchWorld& w) {
             w.theater.width = w.theater.height = fx(123.0f);
             w.theater.water_rules = false;
         }},
        {"entities", [](MatchWorld& w) { for (int i = 0; i < 5; ++i) w.entities.create_entity(); }},
        // The modules' table components stay when their entity ends, so they are the ones to look for.
        {"components", [](MatchWorld& w) {
             w.components.add_component(4000, Position{fx(1.0f), fx(2.0f), fx(3.0f)});
             w.components.add_component(3, PendingFire{});
             w.components.add_component(3, AttackOrder{});
             w.components.add_component(5, FlightDeckOperations{});
             w.components.add_component(5, SafeReturnCacheEntry{});
             assign_capability(w.components, 900, SeizureCapability::SEIZURE);
         }},
        {"roster", [](MatchWorld& w) { w.roster.counts = {40, 50, 60}; }},
        {"command_log", [](MatchWorld& w) { w.command_log.push_back(InputCommand{}); }},
        {"commands", [](MatchWorld& w) { w.commands.inject_local_command(InputCommand{}); }},
        {"match", [east](MatchWorld& w) {
             w.match.player_post = 3;
             w.match.enemy_post = 4;
             w.match.result = 1;
             w.match.victory_reason = 1;
             w.match.player_faction = east;
             w.match.enemy_faction = FactionId::INDUSTRIAL_EXPERIMENTAL;
             w.match.key_sites = {1, 2};
             w.match.key_sites_required = 2;
             w.match.key_site_hold_ticks_required = 9;
             w.match.key_sites_held = {1, 2, 3};
             w.match.key_site_hold_ticks = {4, 5, 6};
             w.match.start_tick = 77;
         }},
        {"sites", [](MatchWorld& w) {
             w.sites.claims.push_back({});
             w.sites.captures.push_back({1, 2, 3});
         }},
        {"fuel", [](MatchWorld& w) {
             w.fuel.captures.push_back({1, 2});
             w.fuel.shipments.push_back({});
             w.fuel.ground_burn = true;
             w.fuel.starved = {1, 2, 3};
             w.fuel.reasons = {"a", "b", "c"};
         }},
        {"power_work", [](MatchWorld& w) {
             w.power_work.tasks.push_back(PowerTask{});
             w.power_work.notices = {"a", "b", "c"};
         }},
        {"transport", [](MatchWorld& w) {
             w.transport.by_transport = true;
             w.transport.has_landing_zone = {true, true, true};
             for (auto& zone : w.transport.landing_zones) zone = {fx(5.0f), fx(6.0f)};
             w.transport.inbound.push_back(InboundForce{FactionId::ELITE_PRECISION, UnitType::ELITE_MAIN_BATTLE_TANK, 5000});
             w.transport.routes[0][0] = {true, fx(1.0f), fx(2.0f), fx(3.0f), fx(4.0f)};
             w.transport.next_order_id = 12;
             w.transport.paradrop_sequence = 4;
             w.transport.paradrops_lost = {1, 1, 1};
             w.transport.ships_lost = {2, 2, 2};
         }},
        {"layout", [](MatchWorld& w) {
             w.layout.villages_generated = 99;
             w.layout.feeder_ids.push_back(5);
             w.layout.buildings.push_back({});
         }},
        {"summary", [](MatchWorld& w) { w.summary.built = true; w.summary.base[0] = 500; }},
        {"delivery_rule", [](MatchWorld& w) { w.delivery_rule = {true, 1, fx(77.0f)}; }},
        {"production", [](MatchWorld& w) {
             w.production.next_extractor_id += 5;
             w.production.extraction_count = 3;
             w.production.construction_count = 4;
             w.production.transport_count = 5;
             w.production.unit_slots[FactionId::ELITE_PRECISION] = 3;
             w.production.completed_constructions.push_back({});
         }},
        {"damaged_entities", [](MatchWorld& w) { w.damaged_entities.push_back(3); }},
        {"projectiles", [](MatchWorld& w) {
             w.projectiles.projectiles.push_back(Projectile{});
             w.projectiles.total_spawned = 8;
             w.projectiles.max_projectiles = 3;
         }},
        {"ai", [](MatchWorld& w) {
             w.ai.faction_id = FactionId::INDUSTRIAL_EXPERIMENTAL;
             w.ai.area_min_x = w.ai.area_min_y = w.ai.area_max_x = w.ai.area_max_y = fx(9.0f);
             w.ai.sweep_x = w.ai.sweep_y = fx(9.0f);
             w.ai.objective_x = w.ai.objective_y = fx(9.0f);
             w.ai.sea_orders = 4;
             w.ai.waves_launched = 4;
             w.ai.ticks_since_decision = 3;
             w.ai.port_target = 1;
             w.ai.home_guard.insert(3);
         }},
        {"build_log", [](MatchWorld& w) { w.build_log.placed.push_back({1, 100, Position{}}); }},
        // Earthworks: a pad levelled during the match.
        {"terrain", [](MatchWorld& w) { w.terrain.flatten_rect(fx(0.0f), fx(0.0f), fx(200.0f), fx(200.0f), fx(500.0f)); }},
        {"roads", [](MatchWorld& w) { w.roads.add_completed(fx(0.0f), fx(0.0f), fx(300.0f), fx(0.0f), fx(8.0f)); }},
        {"power_grid", [](MatchWorld& w) {
             w.power_grid.add_node({7000, PowerNodeKind::STATION, fx(0.0f), fx(0.0f), -1, Amount::one(), Amount::zero()});
         }},
        {"ports", [](MatchWorld& w) {
             Port port;
             port.id = 700;
             w.ports.add(port);
         }},
        {"territory", [](MatchWorld& w) {
             TerritoryRig(w.territory).add_installation(fx(0.0f), fx(0.0f), InstallationType::AIRFIELD, FactionId::ELITE_PRECISION);
             TerritoryRig(w.territory).assign_zone(fx(0.0f), fx(0.0f), fx(50.0f), ZoneType::RECONZONE, FactionId::ELITE_PRECISION);
         }},
        {"control_points", [east](MatchWorld& w) {
             w.control_points.begin({ControlPointDefinition{fx(0.0f), fx(0.0f), fx(20.0f)}}, east,
                                    FactionId::INDUSTRIAL_EXPERIMENTAL, 100u);
         }},
        {"reinforcement_delivery", [east](MatchWorld& w) {
             w.reinforcement_delivery.configure(fx(10.0f), fx(11.0f), fx(50.0f), east);
             w.reinforcement_delivery.select_airfield(fx(10.0f), fx(11.0f));
         }},
        {"requisitions", [](MatchWorld& w) {
             w.requisitions.next_order_id = 5;
             RequisitionOrder order{};
             order.order_id = 4;
             order.unit_type = UnitType::ELITE_MAIN_BATTLE_TANK;
             order.faction_id = FactionId::ELITE_PRECISION;
             order.destination_entity_id = 2;
             w.requisitions.orders.push_back(order);
         }},
        {"logistics", [](MatchWorld& w) {
             w.logistics.crashed_aircraft_count = 3;
             w.logistics.stranded_naval_count = 2;
             w.logistics.facility_revision = 40;
             w.logistics.recovery_facilities_by_type[RecoveryFacility::Type::AIRBASE].push_back(3);
             w.logistics.facility_lookup_cache[FacilityLookupKey{}] = {};
             w.logistics.intelligence_memory[5] = Intelligence{5, fx(1.0f), fx(1.0f), 1, 10, Intelligence::Confidence::LOW, false};
         }},
        {"grids", [](MatchWorld& w) {
             for (int cell = 0; cell < 40; ++cell) {
                 w.grids.ground.set_cell(cell, cell, false);
                 w.grids.naval.set_cell(cell, 1, false);
                 w.grids.air.set_cell(cell, 2, false);
             }
             w.grids.ground.set_traversal_cost(3, 3, Fixed::from_int(2));
         }},
        {"spatial", [](MatchWorld& w) { w.spatial.insert(900, fx(1234.0f), fx(0.0f)); }},
        {"sight", [](MatchWorld& w) {
             w.sight.sightings[0][5] = Sighting{};
             w.sight.terrain_revision = 31;
             w.sight.sources.push_back({FactionId::ELITE_PRECISION, fx(0.0f), fx(0.0f), fx(10.0f), fx(1.0f)});
             w.sight.vision.configure(fx(700.0f), fx(900.0f));
             w.sight.intel.configure(fx(700.0f), fx(900.0f));
             w.sight.radar_contacts[1].push_back({fx(1.0f), fx(1.0f)});
             w.sight.active = true;
             w.sight.revision = 55;
         }},
        {"contacts", [](MatchWorld& w) { w.contacts.cells.fill(7); }},
        {"observers", [](MatchWorld& w) {
             w.observers.by_side[0].push_back(3);
             w.observers.active = true;
         }},
        {"events", [](MatchWorld& w) {
             w.events.combat.push_back({});
             w.events.radio[0].push_back({});
             w.events.air_threats[0] = {true, 800};
         }},
        {"playback", [](MatchWorld& w) {
             InputCommand command{};
             command.tick_id = 1;
             command.entity_id = 2;
             w.playback.orders.push_back(command);
         }},
        {"match_record", [](MatchWorld& w) {
             w.match_record.begin(3, Fixed::from_int(100));
             w.match_record.set_info("left_over", "yes");
             w.match_record.add_hash(1, 2);
         }},
    };
}

}  // namespace

TEST(a_reused_simulation_starts_clean_whatever_any_resource_held) {
    Simulation fresh;
    set_up(fresh);
    const std::vector<uint8_t> clean = saved(fresh);
    const std::string clean_record = test_access(fresh).match_record().to_json();

    const auto known = spoils();
    std::string left_behind;
    std::size_t listed = 0;
    for (const WorldResourceInfo& resource : kWorldResources) {
        ++listed;
        const auto spoil = known.find(resource.name);
        if (spoil == known.end()) {
            throw std::runtime_error(std::string("no way here to spoil the resource ") + resource.name +
                                     ": add one, and see that start() or the set-up path puts it back");
        }
        Simulation reused;
        set_up(reused);
        spoil->second(WorldReuseProbe::world(reused));
        reused.stop();
        set_up(reused);
        MatchWorld& world = WorldReuseProbe::world(reused);
        bool clean_again = saved(reused) == clean && reused.full_state_hash() == fresh.full_state_hash() &&
                           test_access(reused).match_record().to_json() == clean_record;
        // What no save holds must be gone too.
        clean_again = clean_again && world.playback.orders.empty() && world.playback.cursor == 0 &&
                      world.events.combat.empty() && world.events.radio[0].empty() && !world.events.air_threats[0].active &&
                      world.observers.by_side[0].empty() && !world.observers.active && world.fuel.reasons[0].empty() &&
                      world.power_work.notices[0].empty();
        if (!clean_again) left_behind += std::string(" ") + resource.name;
    }
    if (!left_behind.empty()) throw std::runtime_error("a second match keeps something of the first's:" + left_behind);
    if (known.size() != listed) throw std::runtime_error("a way to spoil something that is no resource");
}

namespace {

// Some orders a player could give, the same for any simulation holding the same world.
void give_orders(Simulation& simulation) {
    const uint32_t tick = simulation.simulation_tick();
    const auto& summary = simulation.world_summary();
    const auto side = static_cast<FactionId>(summary.faction[0]);
    const auto* home = test_access(simulation).component_manager().get_component<Position>(summary.base[0]);
    if (!home) return;
    if (tick == 3) simulation.issue_move_commands({summary.engineer[0]}, side, home->x + fx(120.0f), home->y + fx(40.0f), fx(4.0f));
    if (tick == 40) simulation.issue_stop_commands({summary.engineer[0]}, side);
}

}  // namespace

TEST(a_reused_simulation_hashes_as_a_new_one_on_every_tick) {
    Simulation reused;
    set_up(reused);
    // A first match, long enough for the AI to have built, moved and seen things, with orders and
    // records of the kinds a match leaves behind.
    for (int tick = 0; tick < 1500; ++tick) {
        give_orders(reused);
        reused.step();
    }
    MatchWorld& world = WorldReuseProbe::world(reused);
    world.requisitions.orders.push_back(RequisitionOrder{});
    world.requisitions.next_order_id = 1;
    reused.stop();

    Simulation fresh;
    set_up(reused);
    set_up(fresh);
    if (reused.full_state_hash() != fresh.full_state_hash()) throw std::runtime_error("the second match does not start as a first one does");
    for (int tick = 0; tick < 700; ++tick) {
        give_orders(reused);
        give_orders(fresh);
        reused.step();
        fresh.step();
        if (reused.full_state_hash() != fresh.full_state_hash()) {
            throw std::runtime_error("a reused simulation parts from a new one at tick " + std::to_string(fresh.simulation_tick()));
        }
    }
}
