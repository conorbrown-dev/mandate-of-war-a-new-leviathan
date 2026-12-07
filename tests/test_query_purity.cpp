// Asking changes nothing. In a network match only one machine checks an order before it is given
// (and previews it, and fills its menus), so anything a host can ask between ticks must leave the
// saved and hashed state alone, or the two machines part. Only the tick applies an order.
#include <algorithm>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "bridge/net_match.hpp"
#include "bridge/orders.hpp"
#include "bridge/snapshot.hpp"
#include "ecs/components/faction.hpp"
#include "logistics/flight_deck_orders.hpp"
#include "logistics/intelligence_records.hpp"
#include "production/queue_orders.hpp"
#include "simulation/command_manager.hpp"
#include "simulation/save_game.hpp"
#include "simulation/simulation.hpp"
#include "simulation/world_setup.hpp"
#include "territory/installations.hpp"
#include "util/host_io.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/naval_return_world.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {

void check(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error(reason);
}

InputCommand return_order(const Simulation& simulation, EntityId ship, int side) {
    InputCommand command{};
    command.tick_id = simulation.simulation_tick() + 1;
    command.entity_id = ship;
    command.player_id = simulation.world_summary().faction[side];
    command.cmd_type = static_cast<uint8_t>(CommandType::RETURN);
    return command;
}

void check_same(const Simulation& asked, const Simulation& left_alone, const std::string& after) {
    check(asked.full_state_hash() == left_alone.full_state_hash(), "the state hashes differ after " + after);
    check(save_to_bytes(asked) == save_to_bytes(left_alone), "the saves differ after " + after);
}

// Swallows the many refusals the sweep below provokes; everything else goes where it went.
class QuietHost final : public HostIo {
public:
    QuietHost() : under_(host_io()) { set_host_io(this); }
    ~QuietHost() override { set_host_io(&under_); }
    std::optional<std::string> read_text(const std::string& path) override { return under_.read_text(path); }
    bool write_text(const std::string& path, const std::string& text) override { return under_.write_text(path, text); }
    std::string data_path(const std::string& filename) override { return under_.data_path(filename); }
    void log(const std::string&) override {}

private:
    HostIo& under_;
};

// Runs one question and sees whether the match is what it was. A question that wrote is noted, and
// the match is put back, so that each writer is found on its own.
class Audit {
public:
    explicit Audit(Simulation& simulation)
        : simulation_(simulation), hash_(simulation.full_state_hash()), bytes_(save_to_bytes(simulation)) {}

    void ask(const std::string& name, const std::function<void()>& question) {
        question();
        if (simulation_.full_state_hash() == hash_ && save_to_bytes(simulation_) == bytes_) return;
        writers_.insert(name);
        const std::string problem = load_from_bytes(simulation_, bytes_);
        check(problem.empty(), "the match could not be put back after " + name + ": " + problem);
    }

    const std::set<std::string>& writers() const { return writers_; }

private:
    Simulation& simulation_;
    const uint64_t hash_;
    const std::vector<uint8_t> bytes_;
    std::set<std::string> writers_;
};

// Every question and every order, over a spread of units, places and arguments.
void ask_everything(Simulation& simulation, Audit& audit, const test::ReturnShips& ships,
                    const std::vector<EntityId>& units) {
    const Simulation& match = simulation;
    const FactionId sides[] = {static_cast<FactionId>(match.world_summary().faction[0]),
                               static_cast<FactionId>(match.world_summary().faction[1])};
    std::vector<EntityId> subjects = units;
    for (int side = 0; side < 2; ++side) {
        subjects.push_back(match.world_summary().base[side]);
        subjects.push_back(match.world_summary().engineer[side]);
        subjects.push_back(ships.at_base[side]);
        subjects.push_back(ships.far_out[side]);
    }
    subjects.push_back(INVALID_ENTITY);

    const EntityId post = match.world_summary().base[0];
    const Fixed home_x = match.get_unit_x(post), home_y = match.get_unit_y(post);
    const std::vector<GridPoint> places = {
        {home_x, home_y},
        {home_x + Fixed::from_int(300), home_y},
        {home_x, home_y + Fixed::from_int(260)},
        {Fixed::zero(), Fixed::zero()},
        {home_x + Fixed::from_int(5000), home_y - Fixed::from_int(3000)},
    };
    std::vector<UnitType> types;
    for (const auto& [type, prototype] : get_unit_prototypes()) types.push_back(type);

    // The one judgement of a command, for every command type.
    std::vector<uint32_t> extras = {0, 1, 3, 100, 0xFFFFu, static_cast<uint32_t>(ships.far_out[1]),
                                    static_cast<uint32_t>(match.world_summary().engineer[1])};
    for (const uint32_t flag : {Simulation::STRUCTURE_ORDER_FLAG, Simulation::PARADROP_ORDER_FLAG,
                                Simulation::FUEL_SHIPMENT_ORDER_FLAG, Simulation::ROAD_DELIVERY_ORDER_FLAG,
                                Simulation::RAIL_DELIVERY_ORDER_FLAG, Simulation::SEA_DELIVERY_ORDER_FLAG,
                                Simulation::NAVAL_ORDER_FLAG}) {
        extras.push_back(flag);
        extras.push_back(flag | static_cast<uint32_t>(UnitType::ELITE_PATROL_BOAT));
    }
    extras.push_back(Simulation::power_order_extra(Simulation::PowerOrder::SEVER_LINE, 101));
    for (unsigned type = 0; type <= static_cast<unsigned>(CommandType::ENGINEER_BUILD) + 1; ++type) {
        audit.ask("validate_command type " + std::to_string(type), [&] {
            for (const EntityId subject : subjects) {
                for (const uint32_t extra : extras) {
                    for (int side = 0; side < 2; ++side) {
                        InputCommand command = return_order(match, subject, side);
                        command.cmd_type = static_cast<uint8_t>(type);
                        command.extra = extra;
                        match.validate_command(command, command.tick_id);
                        command.target_x = 120;
                        command.target_y = -40;
                        match.validate_command(command, command.tick_id);
                    }
                }
            }
        });
    }

    // Refusals and previews.
#define ASK(name, ...) audit.ask(#name, [&] { __VA_ARGS__; })
#define FOR_PLACES(...) \
    for (const FactionId side : sides) \
        for (const auto& [x, y] : places) { __VA_ARGS__; }
    ASK(structure_order_refusal, FOR_PLACES(for (uint8_t s = 0; s < 4; ++s) match.structure_order_refusal(side, s, x, y)));
    ASK(unit_order_refusal, for (const FactionId side : sides) for (const UnitType t : types) match.unit_order_refusal(side, t));
    ASK(road_order_refusal, FOR_PLACES(for (const EntityId id : subjects) match.road_order_refusal(id, side, x, y, x + Fixed::from_int(400), y)));
    ASK(destroy_site_refusal, for (const EntityId id : subjects) for (const auto& [x, y] : places) match.destroy_site_refusal(id, x, y));
    ASK(reinforcement_zone_refusal, FOR_PLACES(match.reinforcement_zone_refusal(side, x, y)));
    ASK(reinforcement_request_refusal, for (const FactionId side : sides) match.reinforcement_request_refusal(side));
    ASK(fuel_shipment_refusal, for (const FactionId side : sides) { match.fuel_shipment_refusal(side, false); match.fuel_shipment_refusal(side, true); });
    ASK(engineer_build_refusal, FOR_PLACES(for (const EntityId id : subjects) for (const uint16_t b : {0, 3, 100, 102, 900}) match.engineer_build_refusal(id, side, b, x, y)));
    ASK(power_order_refusal, for (const EntityId id : subjects) for (int order = 0; order < 6; ++order) match.power_order_refusal(id, static_cast<Simulation::PowerOrder>(order), 101));
    ASK(delivery_refusal, for (const FactionId side : sides) for (const UnitType t : types) match.delivery_refusal(side, t));
    ASK(delivery_refusal_via, for (const FactionId side : sides) for (const UnitType t : types) for (int mode = 0; mode < 3; ++mode) match.delivery_refusal_via(side, t, static_cast<Simulation::GroundTransport>(mode)));
    ASK(sea_delivery_refusal, for (const FactionId side : sides) for (const UnitType t : types) for (const uint32_t port : {0u, 1u, 2u}) match.sea_delivery_refusal(side, t, port));
    ASK(naval_order_refusal, for (const FactionId side : sides) for (const UnitType t : types) match.naval_order_refusal(side, t));
    ASK(paradrop_refusal, FOR_PLACES(for (const UnitType t : types) match.paradrop_refusal(side, t, x, y, 3)));
    ASK(paradrop_ticks, for (const UnitType t : types) for (const auto& [x, y] : places) match.paradrop_ticks(t, x));
    ASK(structure_site_occupied, for (const EntityId id : subjects) for (const auto& [x, y] : places) match.structure_site_occupied(id, 2, x, y));
    ASK(resolve_structure_site, for (const EntityId id : subjects) for (const auto& [x, y] : places) match.resolve_structure_site(id, 2, x, y, Fixed::from_int(200)));
    ASK(assess_structure_site, for (const auto& [x, y] : places) for (uint8_t s = 0; s < 4; ++s) match.assess_structure_site(s, x, y));
    ASK(validate_structure_placement, for (const auto& [x, y] : places) match.validate_structure_placement(2, x, y));
    ASK(structure_site_claimed, for (const auto& [x, y] : places) match.structure_site_claimed(2, x, y));
    ASK(build_grid, (void)match.build_grid());
    ASK(snap_structure_site, for (const auto& [x, y] : places) (void)match.snap_structure_site(2, x, y));
    ASK(validate_engineer_placement, for (const auto& [x, y] : places) match.validate_engineer_placement(x, y));
    ASK(validate_road_placement, for (const auto& [x, y] : places) match.validate_road_placement(x, y, x + Fixed::from_int(400), y));
    ASK(is_land_position, for (const auto& [x, y] : places) match.is_land_position(x, y));
    ASK(structure_queued, for (const FactionId side : sides) for (uint8_t s = 0; s < 4; ++s) match.structure_queued(side, s));
    ASK(needs_delivery, for (const UnitType t : types) { match.needs_delivery(t); match.is_warship(t); });
    ASK(transport_route, for (const FactionId side : sides) { match.transport_route(side, Simulation::GroundTransport::ROAD); match.transport_route(side, Simulation::GroundTransport::RAIL); });
    ASK(landing_site, for (const FactionId side : sides) { Fixed x, y; match.landing_site(side, x, y); });
    ASK(cargo_types, for (const FactionId side : sides) { match.cargo_ship_type(side); match.cargo_aircraft_type(side); });
    ASK(choose_port, for (const FactionId side : sides) { match.choose_port(side); match.sea_lane_contested(side, 1); });
    ASK(port_attack_target, FOR_PLACES(match.port_attack_target(side, x, y)));

    // Sight and intelligence.
    ASK(sight, FOR_PLACES(match.is_position_visible_to(side, x, y); match.can_see(side, x, y); match.can_see_sky(side, x, y); match.find_nearest_visible_enemy(side, x, y)));
    ASK(is_visible_to, for (const FactionId side : sides) for (const EntityId id : subjects) match.is_visible_to(side, id));
    ASK(seen, for (const FactionId side : sides) { match.seen_enemies(side); match.last_known(side); match.radar_contacts(side); match.intelligence_records(side); });
    ASK(vision, match.vision_active(); match.vision_revision(); match.vision_map(); match.intelligence_observers(); match.tracking_player_intelligence());

    // What a unit is and is doing.
    ASK(unit_reads, for (const EntityId id : subjects) {
        Fixed altitude, distance, factor, speed;
        mow::sim::Angle heading, wanted;
        Amount a, b;
        FactionId faction;
        std::vector<std::pair<Fixed, Fixed>> route;
        match.get_unit_x(id); match.get_unit_y(id); match.get_unit_heading(id); match.get_unit_health(id, a, b);
        match.get_unit_is_dead(id); match.get_unit_faction_id(id, faction); match.has_move_target(id);
        match.is_making_room(id); match.get_unit_waypoints(id); match.queued_waypoint_count(id);
        match.get_unit_route(id, route); match.get_unit_off_road_state(id, a, distance, factor);
        match.get_unit_steering_state(id, heading, wanted, speed);
        match.get_aircraft_approach_pose(id, altitude, heading, wanted);
        match.is_construction_unit(id); match.on_recon_flight(id); match.navigation_for(id);
        for (const FactionId side : sides) { match.may_see_orders(side, id); match.intelligence_age_ticks(side, id); match.is_intelligence_stale(side, id); }
    });

    // The match as a whole.
    ASK(clock, match.is_running(); match.match_has_started(); match.match_under_way(); match.simulation_tick(); match.playing_back(); match.ai_enabled());
    ASK(lists, match.get_state(); match.get_entity_list(); match.entity_count(); match.entity_epoch(); match.command_log(); match.placed_builds(); match.inbound_forces(); match.layout(); match.world_summary(); match.load_error());
    ASK(digests, match.state_hash(); match.full_state_hash(); mow::sim::ByteWriter out; match.write_full_state(out));
    ASK(events, for (const FactionId side : sides) { match.combat_events_after(0, side); match.radio_events_after(0, side); match.combat_event_cursor(side); match.radio_event_cursor(side); } match.combat_event_cursor());
    ASK(side_figures, for (const FactionId side : sides) {
        match.unit_count(side); match.at_unit_cap(side); match.fuel_starved_units(side); match.paradrops_lost(side);
        match.ships_lost(side); match.inbound_count(side); match.inbound_unit_count(side); match.recon_flights_in_air(side);
        match.fuel_shipment(side); match.fuel_supply_reason(side); match.power_notice(side); match.key_sites_held(side); match.key_site_hold_ticks(side);
        match.with_whole_groups(subjects, side);
    });
    ASK(rules, match.unit_cap_per_player(); match.ground_fuel_burn(); match.forces_by_transport(); match.delivery_rule());
    ASK(result, match.match_result(); match.match_victory_reason(); match.key_sites_required(); match.key_site_hold_ticks_required(); match.match_ticks(); match.match_record());
    ASK(economy_lists, match.fuel_depots(); match.material_sites(); match.power_tasks(); match.shells_fired(); match.projectiles(); match.requisitions());
    ASK(resources, match.logistics_state(); match.production(); match.command_manager().get_local_commands(); match.component_manager(); match.territory(); match.spatial_grid(); match.terrain(); match.road_network(); match.control_point_battle(); match.reinforcement_delivery(); match.port_network(); match.power_grid());
    ASK(ai_manager, const AIManager& ai = match.ai_manager(); ai.state(); ai.get_visible_units(); ai.get_enemy_units(); ai.scout_count(); ai.doctrine(); ai.difficulty(); ai.next_wave_size(); ai.port_squad_size());
    // Routes and flow fields, on the grids the host is handed.
    ASK(pathfinding, for (const Pathfinding* grid : {&match.pathfinding(), &match.naval_pathfinding()}) for (const auto& [x, y] : places) {
        grid->find_path(home_x, home_y, x, y); grid->flow_direction(home_x, home_y, x, y); grid->has_line_of_sight(home_x, home_y, x, y);
    });
    // What the build catalog asks beside the questions above (gd_extension.cpp, get_build_catalog).
    ASK(build_catalog, for (const FactionId side : sides) {
        const ProductionState& production = match.production();
        const EntityId line = construction::faction_line(production, side);
        for (const UnitType t : types) { construction::unit_metal_cost(side, t); construction::can_queue_unit(production, line, side, t); }
        for (uint8_t s = 0; s < 4; ++s) construction::can_queue_structure(production, line, side, s);
        territory::has_active_installation(match.territory(), side, InstallationType::AIRFIELD);
    });
    // The flight-deck and contact readings of the native skirmish view.
    ASK(logistics_reads, for (const EntityId id : subjects) {
        air::takeoff_queue_size(match.component_manager(), id); air::landing_queue_size(match.component_manager(), id);
        air::active_runway_operations(match.component_manager(), id); air::find_intelligence(match.component_manager(), match.logistics_state(), id);
    });
    // The bridge's own readings. (It holds the simulation writable, as a host does.)
    ASK(bridge_snapshot, bridge::SnapshotHistory history(simulation); history.capture();
        std::vector<int32_t> ids(subjects.begin(), subjects.end()); bridge::PresentedPoses poses; history.poses(ids, 0.5, poses));
    ASK(bridge_net_status, bridge::NetMatch net(simulation); net.status());

    // Every issuer, with a sink that takes the order and with one that does not, which is all a
    // network match does with a host's order on the machine that gives it.
    for (const bool accept : {true, false}) {
        const std::string how = accept ? " (sink takes)" : " (sink refuses)";
        const auto order = [&](const char* name, const std::function<void()>& give) {
            audit.ask(name + how, [&] {
                const Simulation::OrderSink before = simulation.set_order_sink([accept](const std::vector<InputCommand>&) { return accept; });
                give();
                simulation.set_order_sink(before);
            });
        };
#define ORDER(name, ...) order(#name, [&] { __VA_ARGS__; })
        ORDER(issue_return_commands, for (const EntityId id : subjects) for (const FactionId side : sides) simulation.issue_return_commands({id}, side));
        ORDER(issue_stop_commands, for (const EntityId id : subjects) for (const FactionId side : sides) simulation.issue_stop_commands({id}, side));
        ORDER(issue_attack_commands, for (const EntityId id : subjects) for (const FactionId side : sides) simulation.issue_attack_commands({id}, side, ships.far_out[1]));
        ORDER(issue_move_commands, FOR_PLACES(for (const EntityId id : subjects) simulation.issue_move_commands({id}, side, x, y, Fixed::from_int(4))));
        ORDER(issue_build_commands, FOR_PLACES(for (const EntityId id : subjects) simulation.issue_build_commands({id}, side, x, y, 0)));
        ORDER(issue_harvest_commands, FOR_PLACES(for (const EntityId id : subjects) simulation.issue_harvest_commands({id}, side, x, y)));
        ORDER(issue_defend_commands, FOR_PLACES(for (const EntityId id : subjects) simulation.issue_defend_commands({id}, side, x, y)));
        ORDER(issue_install_commands, FOR_PLACES(for (const EntityId id : subjects) simulation.issue_install_commands({id}, side, x, y, InstallationType::FORWARD_OPERATING_BASE)));
        ORDER(issue_commands, for (const EntityId id : subjects) for (const FactionId side : sides) for (unsigned t = 0; t <= 17; ++t) simulation.issue_commands({id}, side, static_cast<CommandType>(t)));
        ORDER(submit_commands, for (const EntityId id : subjects) for (int side = 0; side < 2; ++side) simulation.submit_commands({return_order(match, id, side)}));
        ORDER(encode_orders, simulation.encode_orders([&] { for (int side = 0; side < 2; ++side) simulation.issue_return_commands({ships.at_base[side]}, sides[side]); }));
        ORDER(issue_structure_command, FOR_PLACES(for (const EntityId id : subjects) simulation.issue_structure_command(id, side, 2, x, y)));
        ORDER(issue_faction_structure_command, FOR_PLACES(simulation.issue_faction_structure_command(side, 2, x, y)));
        ORDER(issue_queue_unit_command, FOR_PLACES(for (const UnitType t : types) simulation.issue_queue_unit_command(side, t, x, y)));
        ORDER(issue_queue_road_command, FOR_PLACES(for (const EntityId id : subjects) simulation.issue_queue_road_command(id, side, x, y, x + Fixed::from_int(400), y)));
        ORDER(issue_destroy_site_command, FOR_PLACES(for (const EntityId id : subjects) simulation.issue_destroy_site_command(id, side, x, y)));
        ORDER(issue_reinforcement_zone_command, FOR_PLACES(simulation.issue_reinforcement_zone_command(side, x, y)));
        ORDER(issue_reinforcement_request_command, for (const FactionId side : sides) simulation.issue_reinforcement_request_command(side));
        ORDER(issue_engineer_build_command, FOR_PLACES(for (const EntityId id : subjects) simulation.issue_engineer_build_command(id, side, 102, x, y)));
        ORDER(issue_power_command, for (const EntityId id : subjects) for (const FactionId side : sides) simulation.issue_power_command(id, side, Simulation::PowerOrder::SEVER_LINE, 101));
        ORDER(issue_fuel_shipment_command, for (const FactionId side : sides) { simulation.issue_fuel_shipment_command(side, false); simulation.issue_fuel_shipment_command(side, true); });
        ORDER(issue_ground_transport_command, for (const FactionId side : sides) for (const UnitType t : types) simulation.issue_ground_transport_command(side, t, Simulation::GroundTransport::ROAD));
        ORDER(issue_naval_command, for (const FactionId side : sides) for (const UnitType t : types) simulation.issue_naval_command(side, t));
        ORDER(issue_sea_delivery_command, for (const FactionId side : sides) for (const UnitType t : types) simulation.issue_sea_delivery_command(side, t, 0));
        ORDER(issue_paradrop_command, FOR_PLACES(for (const UnitType t : types) simulation.issue_paradrop_command(side, t, x, y, 2)));
#undef ORDER
    }
#undef FOR_PLACES
#undef ASK
}

std::string read_file(const char* path) {
    std::ifstream in(path, std::ios::binary);
    check(in.good(), std::string("cannot read ") + path);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

}  // namespace

TEST(checking_a_ships_return_order_on_one_machine_changes_no_state) {
    Simulation asked, left_alone;
    const test::ReturnShips ships = test::build_return_world(asked);
    test::build_return_world(left_alone);
    check_same(asked, left_alone, "building");
    for (int tick = 0; tick < 3; ++tick) { asked.step(); left_alone.step(); }

    const auto side = static_cast<FactionId>(asked.world_summary().faction[0]);
    const auto accepted = [&] { return return_order(asked, ships.at_base[0], 0); };
    const auto refused = [&] { return return_order(asked, ships.far_out[0], 0); };

    check(!asked.validate_command(refused(), asked.simulation_tick() + 1), "the far boat's return is refused");
    check_same(asked, left_alone, "checking a return that is refused");
    check(asked.validate_command(accepted(), asked.simulation_tick() + 1), "the docked boat's return is accepted");
    check_same(asked, left_alone, "checking a return that is accepted");

    check(asked.issue_return_commands({ships.far_out[0]}, side) == 0, "the refused order is not given");
    check_same(asked, left_alone, "giving a refused order with no sink");

    size_t taken = 0;
    asked.set_order_sink([&](const std::vector<InputCommand>& commands) { taken += commands.size(); return true; });
    check(asked.issue_return_commands({ships.at_base[0]}, side) == 1 && taken == 1, "the sink takes the order");
    check_same(asked, left_alone, "handing a return to the order sink");
    check(asked.issue_return_commands({ships.far_out[0]}, side) == 0, "refused before the sink");
    check_same(asked, left_alone, "a refused order in front of a sink");
    asked.set_order_sink(nullptr);
    check(asked.encode_orders([&] { asked.issue_return_commands({ships.at_base[0]}, side); }).size() == 1, "encoded");
    check_same(asked, left_alone, "encoding a return");

    for (int tick = 0; tick < 20; ++tick) {
        asked.step();
        left_alone.step();
        check(asked.full_state_hash() == left_alone.full_state_hash(), "and the matches go on alike");
    }
}

// The other half: when the tick applies the order, the naval-base lookup is still remembered, and a
// match given the order through an issuer goes exactly as one that is only handed the command, as a
// replay or a network peer is.
TEST(applying_a_ships_return_order_remembers_the_naval_base_lookup) {
    Simulation given, handed;
    const test::ReturnShips ships = test::build_return_world(given);
    test::build_return_world(handed);
    given.step();
    handed.step();
    check(given.logistics_state().facility_lookup_cache.empty(), "nothing has been looked up yet");

    const InputCommand command = return_order(handed, ships.at_base[0], 0);
    check(given.issue_return_commands({ships.at_base[0]}, static_cast<FactionId>(command.player_id)) == 1, "given");
    check(handed.queue_received_commands({command}), "handed over");
    for (int tick = 0; tick < 5; ++tick) {
        given.step();
        handed.step();
        check(given.full_state_hash() == handed.full_state_hash(), "both apply it alike");
    }
    const auto& cache = given.logistics_state().facility_lookup_cache;
    check(cache.size() == 1, "the lookup made as the order ran is remembered, and is state");
    check(cache.begin()->first.type == RecoveryFacility::Type::NAVAL_BASE &&
              cache.begin()->second.origin_x == given.get_unit_x(ships.at_base[0]),
          "it is the docked boat's lookup of a naval base");
}

TEST(no_question_a_host_asks_between_ticks_changes_state) {
    Simulation simulation;
    const test::ReturnShips ships = test::build_return_world(simulation);
    WorldSetup setup(simulation);
    // Aircraft too: their way home is estimated and cached by the tick.
    const EntityId post = simulation.world_summary().base[0];
    std::vector<EntityId> units;
    for (const UnitType type : {UnitType::ELITE_T1_FIGHTER, UnitType::ELITE_T1_VTOL, UnitType::ELITE_MAIN_BATTLE_TANK}) {
        const int made = setup.create_unit(simulation.get_unit_x(post) + Fixed::from_int(80),
                                           simulation.get_unit_y(post), type,
                                           static_cast<FactionId>(simulation.world_summary().faction[0]));
        check(made >= 0, "a unit to ask about");
        units.push_back(static_cast<EntityId>(made));
    }
    const QuietHost quiet;
    std::set<std::string> writers;
    // Before the first tick every cache is cold; later some are warm.
    for (const int ticks : {0, 40}) {
        for (int tick = 0; tick < ticks; ++tick) simulation.step();
        Audit audit(simulation);
        ask_everything(simulation, audit, ships, units);
        writers.insert(audit.writers().begin(), audit.writers().end());
    }
    std::string found;
    for (const std::string& writer : writers) found += "\n    " + writer;
    check(writers.empty(), "these changed the match:" + found);
}

// So that a new question or order is put to the test above: every public const method of
// Simulation, and every issuer, has to be named in this file.
TEST(every_question_of_the_simulation_is_in_the_query_audit) {
    std::string header = read_file("sim/src/simulation/simulation.hpp");
    header = std::regex_replace(header, std::regex("//[^\n]*"), "");
    const size_t begin = header.find("class Simulation {");
    const size_t end = header.find("friend class WorldSetup;");
    check(begin != std::string::npos && end != std::string::npos && begin < end, "the public part of Simulation is found");
    const std::string open = header.substr(begin, end - begin);
    const std::string audit = read_file("tests/test_query_purity.cpp");

    std::set<std::string> methods;
    // name(arguments) const, the arguments possibly over several lines and holding calls.
    const std::regex question(R"((\w+)\((?:[^(){};]|\((?:[^(){};]|\([^(){};]*\))*\))*\)\s*const\b)");
    const std::regex issuer(R"(\b(issue_\w+|submit_commands|encode_orders)\()");
    for (const std::regex* pattern : {&question, &issuer}) {
        for (std::sregex_iterator at(open.begin(), open.end(), *pattern), none; at != none; ++at) methods.insert((*at)[1]);
    }
    check(methods.size() > 150, "the methods are read: " + std::to_string(methods.size()));
    std::string missing;
    for (const std::string& name : methods) {
        if (!std::regex_search(audit, std::regex("\\b" + name + "\\b"))) missing += " " + name;
    }
    check(missing.empty(), "not asked by tests/test_query_purity.cpp:" + missing);
}
