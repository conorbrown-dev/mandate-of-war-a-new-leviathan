// The cross-platform golden (migration step S27).
//
// Plays a fixed set of seeded Broken Strait matches, driven by commands, and records
// Simulation::full_state_hash(), the hash lockstep and saves use, every few ticks. The checked-in
// recording, tests/golden/scripted_match.hashes, must be the same on every supported compiler,
// optimisation level and operating system: there is one file, not one per platform. A difference
// between two builds is a determinism bug to fix in the code.
//
//   mow_scripted_golden                  compare with the checked-in file (the CTest)
//   mow_scripted_golden --record         write it; only for an intended change, committed together
//                                        with the rule or data change that caused it
//   ... --file PATH                      use PATH instead of the checked-in file
//   ... --print --scenario NAME [--every N]
//                                        print one match's hashes (N=1 for every tick), to find the
//                                        exact tick two builds part; compares and writes nothing
//   ... --reload-every N                 every N ticks, save the match, load the save into a new
//                                        Simulation and play on in that one. The comparison is the
//                                        same one, so anything that decides the match and is missing
//                                        from a save shows as a difference (a CTest does this)
//   ... --coverage                       also print each match's event counts
//   ... --verbose                        also print every scripted order that was refused
//
// Exit status: 0 match (or recorded), 1 mismatch, missing file or error. Nothing is written without
// --record.
//
// How a match is set up and played. Each starts from the shipped scenario with a stated seed
// (content::start_world, as the game, the runner and replays do). A few add to the opening, before
// the first tick, what a scenario would otherwise say: stores, units already on the ground, the
// control-point rule. From then on everything is a command (issue_*). In the match the AI plays
// against itself, a second AIManager is held out here for the player's side; it only reads the
// simulation and gives commands, like the one inside it.
//
// Coverage. Each match also counts what happened in it (a port taken, a line cut, a delivery landed,
// and so on). The counts are part of the recording, and a recording is refused unless every system
// named in kRequired happened in some match, so a script that stops reaching a system is noticed.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "ai/ai_doctrine.hpp"
#include "ai/ai_manager.hpp"
#include "content/content_hash.hpp"
#include "content/file_host_io.hpp"
#include "content/match_replay.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/naval_vessel.hpp"
#include "simulation/save_game.hpp"
#include "simulation/simulation.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {

constexpr const char* kDefaultPath = "tests/golden/scripted_match.hashes";
constexpr int kFormat = 1;

Fixed m(int metres) { return Fixed::from_int(metres); }

using Counts = std::map<std::string, std::uint64_t>;

// ---------------------------------------------------------------------------- what happened

const char* command_name(std::uint8_t type) {
    static constexpr const char* kNames[] = {"move", "attack", "stop", "build", "harvest", "return", "defend", "patrol", "retired",
                                             "install", "requisition", "queue_unit", "queue_road", "destroy_site", "select_zone",
                                             "request_reinforcement", "engineer_build"};
    return type < sizeof(kNames) / sizeof(kNames[0]) ? kNames[type] : "unknown";
}

const char* route_name(const Simulation::InboundForce& force) {
    if (force.airdrop) return "paradrop";
    if (force.naval_build) return "warship";
    switch (force.route_mode) {
        case 1: return "road";
        case 2: return "rail";
        case 3: return "sea";
        default: return "air";
    }
}

// Watches a match through what the simulation shows. It reads only.
class Probe {
public:
    void start(Simulation& s) { look(s, false); }
    // A loaded simulation takes over: what is only for a view (the count of combat events) starts
    // again at nothing in it.
    void resume(Simulation& s) { combat_events_ = s.combat_event_cursor(); }
    void after_tick(Simulation& s) { look(s, true); }
    const Counts& counts() const { return counts_; }
    void add(const std::string& name, std::uint64_t amount = 1) {
        if (amount != 0) counts_[name] += amount;
    }

private:
    Counts counts_;
    std::size_t commands_seen_ = 0;
    std::map<std::uint32_t, std::pair<int, bool>> ports_;                 // owner, destroyed
    std::map<std::uint32_t, int> stations_;
    std::map<std::uint32_t, std::pair<int, bool>> lines_;                 // owner, intact
    std::vector<int> control_points_;
    int delivery_state_ = 0;
    std::map<std::string, int> inbound_;                                   // route -> units still coming
    std::array<std::uint32_t, 3> fuel_carriers_{};
    std::array<bool, 3> fuel_by_sea_{};
    std::size_t placed_builds_ = 0;
    std::set<std::uint32_t> roads_done_;
    std::set<EntityId> recon_flights_;
    std::set<EntityId> landed_ferries_;
    std::set<EntityId> sorties_home_;
    std::map<EntityId, int> aircraft_;                                     // status
    std::map<EntityId, std::pair<Fixed, Fixed>> places_;
    std::set<EntityId> alive_;
    std::map<std::uint32_t, int> sites_, depots_;
    std::set<std::pair<int, int>> installations_;
    std::uint64_t combat_events_ = 0;
    std::array<int, 3> paradrops_lost_{}, ships_lost_{};
    int match_result_ = -1;

    void look(Simulation& s, bool count) {
        const auto tally = [&](const std::string& name, std::uint64_t amount = 1) {
            if (count) add(name, amount);
        };

        const auto& log = s.command_log();
        for (; commands_seen_ < log.size(); ++commands_seen_) {
            const InputCommand& command = log[commands_seen_];
            tally(std::string("command.") + command_name(command.cmd_type) + ".side" + std::to_string(command.player_id));
        }

        for (const auto& [id, port] : test_access(s).port_network().ports()) {
            const auto before = ports_.find(id);
            if (before != ports_.end()) {
                if (before->second.first != port.owner) tally("port.changed_hands");
                if (!before->second.second && port.destroyed) tally("port.destroyed");
                if (before->second.second && !port.destroyed) tally("port.repaired");
            }
            ports_[id] = {port.owner, port.destroyed};
        }

        for (const auto& [id, node] : test_access(s).power_grid().nodes()) {
            const auto before = stations_.find(id);
            if (before != stations_.end() && before->second != node.owner) tally("power.station_changed_hands");
            stations_[id] = node.owner;
        }
        for (const auto& [id, line] : test_access(s).power_grid().lines()) {
            const auto before = lines_.find(id);
            if (before != lines_.end()) {
                if (before->second.first != line.owner) tally("power.line_changed_hands");
                if (before->second.second && !line.intact) tally("power.line_cut");
                if (!before->second.second && line.intact) tally("power.line_repaired");
            }
            lines_[id] = {line.owner, line.intact};
        }

        const auto& points = s.control_point_battle().points();
        for (std::size_t i = 0; i < points.size(); ++i) {
            if (i >= control_points_.size()) control_points_.push_back(static_cast<int>(points[i].state));
            if (control_points_[i] != static_cast<int>(points[i].state)) tally("control_point.changed_state");
            control_points_[i] = static_cast<int>(points[i].state);
        }

        const int delivery = static_cast<int>(s.reinforcement_delivery().state());
        if (delivery != delivery_state_) {
            if (delivery == static_cast<int>(ReinforcementDeliveryState::INCOMING)) tally("reinforcement.requested");
            if (delivery == static_cast<int>(ReinforcementDeliveryState::COMPLETED)) tally("reinforcement.arrived");
            delivery_state_ = delivery;
        }

        // Forces on their way, by the road they come: a rise is an order, a fall an arrival or a loss.
        std::map<std::string, int> inbound;
        for (const auto& force : s.inbound_forces()) inbound[route_name(force)] += force.count - force.dropped;
        for (const char* route : {"air", "road", "rail", "sea", "paradrop", "warship"}) {
            const int now = inbound[route], then = inbound_[route];
            if (now > then) tally(std::string("delivery.ordered.") + route, static_cast<std::uint64_t>(now - then));
            if (now < then) tally(std::string("delivery.ended.") + route, static_cast<std::uint64_t>(then - now));
            inbound_[route] = now;
        }
        for (int side = 0; side < 3; ++side) {
            const auto faction = static_cast<FactionId>(side);
            if (s.paradrops_lost(faction) > paradrops_lost_[side]) tally("delivery.paradrop_lost");
            if (s.ships_lost(faction) > ships_lost_[side]) tally("delivery.ship_lost");
            paradrops_lost_[side] = s.paradrops_lost(faction);
            ships_lost_[side] = s.ships_lost(faction);

            const FuelShipment* shipment = s.fuel_shipment(faction);
            const std::uint32_t carrier = shipment ? static_cast<std::uint32_t>(shipment->transport) + 1u : 0u;
            if (carrier != fuel_carriers_[side]) {
                if (fuel_carriers_[side] != 0) tally(fuel_by_sea_[side] ? "fuel.shipment_ended.sea" : "fuel.shipment_ended.air");
                if (shipment) {
                    fuel_by_sea_[side] = shipment->port_id != 0;
                    tally(fuel_by_sea_[side] ? "fuel.shipment_sent.sea" : "fuel.shipment_sent.air");
                }
                fuel_carriers_[side] = carrier;
            }
        }

        for (const auto& depot : s.fuel_depots()) {
            const auto before = depots_.find(depot.id);
            if (before != depots_.end() && before->second != depot.owner) tally("fuel.depot_changed_hands");
            depots_[depot.id] = depot.owner;
        }
        for (const auto& site : s.material_sites()) {
            const auto before = sites_.find(site.id);
            if (before != sites_.end() && before->second != site.owner) tally("economy.material_site_changed_hands");
            sites_[site.id] = site.owner;
        }

        const auto& placed = s.placed_builds();
        if (placed.size() > placed_builds_) tally("engineer.build_placed", placed.size() - placed_builds_);
        placed_builds_ = placed.size();
        for (const RoadSegment& road : s.road_network().segments()) {
            if (road.completed && roads_done_.insert(road.id).second && road.total_ticks > 0) tally("road.completed");
        }
        for (int side = 0; side < 3; ++side) {
            for (const InstallationType type : {InstallationType::FORWARD_OPERATING_BASE, InstallationType::AIRFIELD}) {
                if (test_access(s).territorial_control_manager().has_active_installation(static_cast<FactionId>(side), type) &&
                    installations_.insert({side, static_cast<int>(type)}).second) {
                    tally(type == InstallationType::AIRFIELD ? "construction.airfield_working" : "construction.forward_base_working");
                }
            }
        }

        for (const EntityId id : test_access(s).component_manager().view<ReconFlight>()) {
            if (recon_flights_.insert(id).second) tally("recon.flight");
        }
        for (const EntityId id : test_access(s).component_manager().view<FerryFlight>()) {
            const FerryFlight& flight = *test_access(s).component_manager().get_component<FerryFlight>(id);
            if (flight.landed && landed_ferries_.insert(id).second) tally("air.ferry_landed");
            if (flight.sortie && sorties_home_.insert(id).second) tally("air.sortie_home");
        }

        ComponentManager& components = test_access(s).component_manager();
        std::set<EntityId> alive;
        for (const EntityId id : s.get_entity_list()) {
            const auto* health = components.get_component<Health>(id);
            if (health && health->is_dead) continue;
            alive.insert(id);
            const Fixed x = s.get_unit_x(id), y = s.get_unit_y(id);
            if (const auto* aircraft = components.get_component<Aircraft>(id)) {
                const int status = static_cast<int>(aircraft->status);
                const auto before = aircraft_.find(id);
                if (before != aircraft_.end() && before->second != status) {
                    if (aircraft->status == Aircraft::Status::ON_GROUND) tally("air.landed");
                    if (aircraft->status == Aircraft::Status::AIRBORNE) tally("air.became_airborne");
                    if (aircraft->status == Aircraft::Status::RETURNING) tally("air.turned_for_home");
                }
                aircraft_[id] = status;
            }
            const auto place = places_.find(id);
            if (place != places_.end() && (place->second.first != x || place->second.second != y)) {
                if (components.get_component<NavalVessel>(id)) tally("naval.vessel_ticks_under_way");
                else if (!components.get_component<Aircraft>(id)) tally("ground.unit_ticks_under_way");
            }
            places_[id] = {x, y};
        }
        for (const EntityId id : alive_) {
            if (alive.count(id) == 0) tally("combat.units_gone");
        }
        alive_ = std::move(alive);

        const std::uint64_t events = s.combat_event_cursor();
        if (events > combat_events_) tally("combat.events", events - combat_events_);
        combat_events_ = events;

        if (s.match_result() != match_result_) {
            if (s.match_result() != -1) tally("match.decided");
            match_result_ = s.match_result();
        }
    }
};

// ---------------------------------------------------------------------------- the matches

struct Match;

struct Scripted {
    std::uint32_t tick;                  // given when the simulation is at this tick, so it runs on the next
    std::string what;
    std::function<bool(Match&)> give;    // false when the simulation took no order
};

struct Match {
    std::unique_ptr<Simulation> world = std::make_unique<Simulation>();
    Simulation& sim() const { return *world; }
    ReplaySetup setup;
    std::vector<Scripted> script;
    std::unique_ptr<AIManager> second_ai;   // the player's side, in the match the AI plays against itself
    Probe probe;
    bool verbose = false;
    std::map<std::string, EntityId> unit;   // units the opening named

    FactionId side(int index) const { return static_cast<FactionId>(world->world_summary().faction[index]); }
    EntityId engineer(int index) const { return world->world_summary().engineer[index]; }
    EntityId post(int index) const { return world->world_summary().base[index]; }

    EntityId place(const std::string& name, int x, int y, UnitType type, int side_index) {
        const int id = test_access(*world).create_unit_with_type(m(x), m(y), type, side(side_index));
        if (id <= 0) throw std::runtime_error("the opening could not place " + name);
        unit[name] = static_cast<EntityId>(id);
        return static_cast<EntityId>(id);
    }
    // A construction unit needs flat ground, so it goes on the first spot that takes one, working
    // east and north from the place named, 25 m at a time.
    EntityId place_engineer(const std::string& name, int x, int y, int side_index) {
        for (int dy = 0; dy < 16; ++dy) {
            for (int dx = 0; dx < 16; ++dx) {
                if (world->validate_engineer_placement(m(x + 25 * dx), m(y - 25 * dy))) {
                    return place(name, x + 25 * dx, y - 25 * dy, UnitType::INDUSTRIAL_ENGINEERING, side_index);
                }
            }
        }
        throw std::runtime_error("no ground near the opening's place takes " + name);
    }
    EntityId at_name(const std::string& name) const {
        const auto found = unit.find(name);
        if (found == unit.end()) throw std::runtime_error("no unit named " + name);
        return found->second;
    }
    std::vector<EntityId> named(const std::vector<std::string>& names) const {
        std::vector<EntityId> ids;
        for (const auto& name : names) {
            const EntityId id = at_name(name);
            const auto* health = test_access(*world).component_manager().get_component<Health>(id);
            if (health && !health->is_dead) ids.push_back(id);
        }
        return ids;
    }
    // The newest living unit of a side with this type, or INVALID_ENTITY. Deliveries and builds make
    // units during the match, so a script finds them by what they are.
    EntityId newest(int side_index, UnitType type) {
        EntityId found = INVALID_ENTITY;
        for (const EntityId id : world->get_entity_list()) {
            const auto* data = test_access(*world).component_manager().get_component<UnitData>(id);
            const auto* owner = test_access(*world).component_manager().get_component<Faction>(id);
            const auto* health = test_access(*world).component_manager().get_component<Health>(id);
            if (data && owner && owner->faction_id == side(side_index) && static_cast<UnitType>(data->unit_type) == type &&
                !(health && health->is_dead)) {
                if (found == INVALID_ENTITY || id > found) found = id;
            }
        }
        return found;
    }
    void at(std::uint32_t tick, std::string what, std::function<bool(Match&)> give) {
        script.push_back({tick, std::move(what), std::move(give)});
    }
};

struct Plan {
    std::string name;
    std::uint32_t ticks;
    std::uint32_t every;                     // ticks between recorded hashes
    ReplaySetup setup;
    std::function<void(Match&)> opening;     // runs once, on the world just built
};

ReplaySetup broken_strait(std::uint64_t seed, const char* style = "", const char* difficulty = "") {
    ReplaySetup setup;
    setup.scenario_id = "broken_strait";
    setup.map_size_km = 40;
    setup.has_seed = true;
    setup.seed = seed;
    setup.ai_doctrine = style;
    setup.ai_difficulty = difficulty;
    return setup;
}

// The AI of the scenario against a second one on the player's side, with another style, to the end
// of the match or the last tick.
void ai_against_ai(Match& match, const char* player_style, const char* player_difficulty) {
    const AIDoctrine* doctrine = find_ai_doctrine(player_style);
    const AIDifficulty* difficulty = find_ai_difficulty(player_difficulty);
    if (!doctrine || !difficulty) throw std::runtime_error("the AI style or difficulty is not in the data");
    match.second_ai = std::make_unique<AIManager>();
    match.second_ai->set_player(&test_access(match.sim()).ai_player());
    match.second_ai->set_faction_id(match.side(0));
    match.second_ai->set_doctrine(*doctrine);
    match.second_ai->set_difficulty(*difficulty);
    match.second_ai->configure_assault(m(-19500), m(-19000), m(-5500), m(19000), 6, 4, 24);
}

// Logistics on the player's side with the enemy's AI switched off: every way a force or fuel can
// arrive, building, roads, power, ports, sites, aircraft and warships.
void logistics_opening(Match& match) {
    Simulation& s = match.sim();
    test_access(s).enable_ai(false);
    test_access(s).set_reinforcement_resources(match.side(0), Amount::from_int(250000), Amount::from_int(1500));
    // Units a scenario would start with, near the places the script sends them.
    match.place("harbour_tank", -6300, 2500, UnitType::ELITE_MAIN_BATTLE_TANK, 0);
    match.place("north_tank", -6300, 10800, UnitType::ELITE_MAIN_BATTLE_TANK, 0);
    match.place("grid_tank", -12100, 4300, UnitType::ELITE_MAIN_BATTLE_TANK, 0);
    match.place("station_tank", -10600, 10200, UnitType::ELITE_MAIN_BATTLE_TANK, 0);
    match.place("depot_tank", -9300, 2500, UnitType::ELITE_MAIN_BATTLE_TANK, 0);
    match.place("site_tank", -10600, -3300, UnitType::ELITE_MAIN_BATTLE_TANK, 0);
    match.place("raider", -17600, -10700, UnitType::ELITE_MAIN_BATTLE_TANK, 0);
    match.place_engineer("line_engineer", -12400, 3900, 0);

    const auto engineer_builds = [](std::uint16_t what, int x, int y, bool queued) {
        return [=](Match& g) {
            return g.sim().issue_engineer_build_command(g.engineer(0), g.side(0), what, m(x), m(y), queued) > 0;
        };
    };
    const auto move = [](const char* name, int x, int y) {
        return [=](Match& g) {
            const auto ids = g.named({name});
            return !ids.empty() && g.sim().issue_move_commands(ids, g.side(0), m(x), m(y), m(10)) > 0;
        };
    };
    const auto power = [](const char* name, Simulation::PowerOrder order, std::uint32_t target) {
        return [=](Match& g) {
            const auto ids = g.named({name});
            return !ids.empty() && g.sim().issue_power_command(ids.front(), g.side(0), order, target) > 0;
        };
    };
    const auto deliver = [](UnitType type, Simulation::GroundTransport mode) {
        return [=](Match& g) { return g.sim().issue_ground_transport_command(g.side(0), type, mode) > 0; };
    };
    const auto build = [](UnitType type) {
        return [=](Match& g) {
            return g.sim().issue_queue_unit_command(g.side(0), type, m(-12300), m(600)) > 0;
        };
    };

    match.at(1, "engineer builds an airfield", engineer_builds(102, -12500, 900, false));
    match.at(2, "road by land", deliver(UnitType::ELITE_MAIN_BATTLE_TANK, Simulation::GroundTransport::ROAD));
    match.at(3, "rail", deliver(UnitType::ELITE_ANTI_AIR, Simulation::GroundTransport::RAIL));
    match.at(4, "tank to the home port", move("harbour_tank", -5740, 2500));
    match.at(5, "tank to the harbour power station", power("station_tank", Simulation::PowerOrder::CAPTURE_STATION, 1));
    match.at(6, "tank to take the road-head line", power("grid_tank", Simulation::PowerOrder::CAPTURE_LINE, 101));
    match.at(7, "tank to take a fuel depot", [](Match& g) {
        const auto ids = g.named({"depot_tank"});
        return !ids.empty() && g.sim().issue_harvest_commands(ids, g.side(0), m(-9000), m(2500)) > 0;
    });
    match.at(8, "tank to take a materials site", [](Match& g) {
        const auto ids = g.named({"site_tank"});
        return !ids.empty() && g.sim().issue_harvest_commands(ids, g.side(0), m(-10500), m(-3500)) > 0;
    });
    match.at(9, "raider cuts the enemy's pylon line", power("raider", Simulation::PowerOrder::SEVER_LINE, 106));
    match.at(10, "tank to the north port", move("north_tank", -5740, 11000));
    match.at(20, "first recon plane", build(static_cast<UnitType>(14)));
    match.at(40, "sea delivery", [](Match& g) {
        return g.sim().issue_sea_delivery_command(g.side(0), UnitType::ELITE_MAIN_BATTLE_TANK, 0) > 0;
    });
    match.at(41, "second in the same convoy", [](Match& g) {
        return g.sim().issue_sea_delivery_command(g.side(0), UnitType::ELITE_ANTI_AIR, 0) > 0;
    });
    match.at(60, "warship at the home port", [](Match& g) {
        return g.sim().issue_naval_command(g.side(0), UnitType::ELITE_PATROL_BOAT) > 0;
    });
    match.at(80, "fuel by sea", [](Match& g) { return g.sim().issue_fuel_shipment_command(g.side(0), true) > 0; });
    match.at(100, "road from the post", [](Match& g) {
        return g.sim().issue_queue_road_command(g.engineer(1 - 1), g.side(0), m(-12900), m(600), m(-12900), m(1100)) > 0;
    });

    // Once the airfield stands: air deliveries, aircraft, the delivery zone and fuel by air.
    for (std::uint32_t tick = 1500; tick <= 6000; tick += 500) {
        match.at(tick, "forward base near the engineer", [](Match& g) {
            const Fixed x = g.sim().get_unit_x(g.engineer(0)), y = g.sim().get_unit_y(g.engineer(0));
            return g.sim().issue_install_commands({g.engineer(0)}, g.side(0), x + m(60), y,
                                                       InstallationType::FORWARD_OPERATING_BASE) > 0;
        });
        if (tick >= 2500) break;
    }
    match.at(2600, "air delivery", build(UnitType::ELITE_MAIN_BATTLE_TANK));
    match.at(2601, "fighter ferries in", build(UnitType::ELITE_T1_FIGHTER));
    match.at(2602, "VTOL", build(UnitType::ELITE_T1_VTOL));
    match.at(5800, "fuel by air, after the sea shipment is in", [](Match& g) { return g.sim().issue_fuel_shipment_command(g.side(0), false) > 0; });
    match.at(2610, "paradrop a stick of scout cars near the post", [](Match& g) {
        return g.sim().issue_paradrop_command(g.side(0), static_cast<UnitType>(13), m(-12300), m(800), 3) > 0;
    });
    match.at(2620, "choose the delivery zone", [](Match& g) {
        return g.sim().issue_reinforcement_zone_command(g.side(0), m(-12500), m(900)) > 0;
    });
    match.at(2640, "request the reinforcement", [](Match& g) { return g.sim().issue_reinforcement_request_command(g.side(0)) > 0; });
    match.at(2700, "repair the road-head line if it is cut", power("grid_tank", Simulation::PowerOrder::SEVER_LINE, 101));
    match.at(3000, "and an engineer repairs it", power("line_engineer", Simulation::PowerOrder::REPAIR_LINE, 101));
    match.at(3100, "destroy the materials site", [](Match& g) {
        const auto ids = g.named({"site_tank"});
        return !ids.empty() && g.sim().issue_destroy_site_command(ids.front(), g.side(0), m(-10500), m(-3500)) > 0;
    });
    for (const std::uint32_t tick : {3600u, 4200u, 4800u}) {
        match.at(tick, "patrol boat to sea", [](Match& g) {
            const EntityId boat = g.newest(0, UnitType::ELITE_PATROL_BOAT);
            return boat != INVALID_ENTITY && g.sim().issue_move_commands({boat}, g.side(0), m(-4300), m(4200), m(10)) > 0;
        });
        match.at(tick + 20, "fighter goes out", [](Match& g) {
            const EntityId plane = g.newest(0, UnitType::ELITE_T1_FIGHTER);
            return plane != INVALID_ENTITY && g.sim().issue_move_commands({plane}, g.side(0), m(-9000), m(5000), m(10)) > 0;
        });
        match.at(tick + 300, "fighter returns", [](Match& g) {
            const EntityId plane = g.newest(0, UnitType::ELITE_T1_FIGHTER);
            return plane != INVALID_ENTITY && g.sim().issue_return_commands({plane}, g.side(0)) > 0;
        });
        match.at(tick + 450, "VTOL returns", [](Match& g) {
            const EntityId plane = g.newest(0, UnitType::ELITE_T1_VTOL);
            return plane != INVALID_ENTITY && g.sim().issue_return_commands({plane}, g.side(0)) > 0;
        });
        match.at(tick + 310, "VTOL goes out", [](Match& g) {
            const EntityId plane = g.newest(0, UnitType::ELITE_T1_VTOL);
            return plane != INVALID_ENTITY && g.sim().issue_move_commands({plane}, g.side(0), m(-11000), m(3500), m(10)) > 0;
        });
    }
    match.at(4000, "second recon plane", build(static_cast<UnitType>(14)));
    match.at(4100, "recon plane given another target", [](Match& g) {
        const EntityId plane = g.newest(0, static_cast<UnitType>(14));
        return plane != INVALID_ENTITY && g.sim().issue_move_commands({plane}, g.side(0), m(-14500), m(-5000), m(10)) > 0;
    });
}

// Two forces a few hundred metres apart ordered into each other, with every combat order.
void ground_combat_opening(Match& match) {
    Simulation& s = match.sim();
    test_access(s).enable_ai(false);
    std::vector<std::string> blue, red;
    for (int i = 0; i < 18; ++i) {
        const std::string b = "blue" + std::to_string(i), r = "red" + std::to_string(i);
        const UnitType blue_type = i % 6 == 0 ? UnitType::ELITE_LONG_RANGE_ARTILLERY
                                 : i % 6 == 3 ? UnitType::ELITE_ANTI_AIR
                                              : UnitType::ELITE_MAIN_BATTLE_TANK;
        const UnitType red_type = i % 6 == 0 ? UnitType::MASS_ASSAULT_VEHICLE
                                : i % 6 == 3 ? UnitType::MASS_ANTI_AIR
                                             : UnitType::MASS_SWARM_TANK;
        match.place(b, -14100 - 25 * (i % 3), -3900 + 30 * (i / 3), blue_type, 0);
        match.place(r, -13100 + 25 * (i % 3), -3900 + 30 * (i / 3), red_type, 1);
        blue.push_back(b);
        red.push_back(r);
    }
    match.place("blue_air", -14500, -3800, UnitType::ELITE_T1_VTOL, 0);
    const auto order = [](std::vector<std::string> names, int side, CommandType type, int x, int y) {
        return [=](Match& g) {
            const auto ids = g.named(names);
            return !ids.empty() && g.sim().issue_commands(ids, g.side(side), type, m(x), m(y)) > 0;
        };
    };
    const auto move = [](std::vector<std::string> names, int side, int x, int y, bool queued) {
        return [=](Match& g) {
            const auto ids = g.named(names);
            return !ids.empty() && g.sim().issue_move_commands(ids, g.side(side), m(x), m(y), m(12), queued) > 0;
        };
    };
    const std::vector<std::string> blue_front(blue.begin(), blue.begin() + 9), blue_rear(blue.begin() + 9, blue.end());
    const std::vector<std::string> red_front(red.begin(), red.begin() + 9), red_rear(red.begin() + 9, red.end());
    match.at(1, "blue forms up", move(blue_front, 0, -13800, -3750, false));
    match.at(1, "red advances", move(red_front, 1, -13700, -3750, false));
    match.at(2, "blue rear patrols", order(blue_rear, 0, CommandType::PATROL, -13900, -3500));
    match.at(2, "red rear defends", order(red_rear, 1, CommandType::DEFEND, -13200, -3700));
    match.at(3, "the VTOL covers", move({"blue_air"}, 0, -13500, -3750, false));
    match.at(60, "blue front then falls back, queued", move(blue_front, 0, -14000, -3950, true));
    match.at(400, "blue front stops", [blue_front](Match& g) {
        const auto ids = g.named(blue_front);
        return !ids.empty() && g.sim().issue_stop_commands(ids, g.side(0)) > 0;
    });
    for (const std::uint32_t tick : {420u, 600u, 900u, 1300u}) {
        match.at(tick, "blue attacks the first red it sees", [blue](Match& g) {
            const EntityId target = g.sim().find_nearest_visible_enemy(g.side(0), m(-13700), m(-3750), m(5000));
            if (target == INVALID_ENTITY) return false;
            bool any = false;
            for (const EntityId id : g.named(blue)) any = g.sim().issue_attack_commands({id}, g.side(0), target) > 0 || any;
            return any;
        });
        match.at(tick + 50, "red presses", move(red, 1, -14000, -3750, false));
        match.at(tick + 100, "blue presses", move(blue_rear, 0, -13300, -3750, false));
    }
}

// The control-point rule over three points, fought over by command.
void control_point_opening(Match& match) {
    Simulation& s = match.sim();
    test_access(s).enable_ai(false);
    const std::vector<ControlPointDefinition> points = {
        {m(-13600), m(1200), m(60)}, {m(-13600), m(1600), m(60)}, {m(-13600), m(2000), m(60)}};
    if (!test_access(s).begin_control_point_battle(points, match.side(0), match.side(1), 400)) {
        throw std::runtime_error("the control-point rule was refused");
    }
    for (int i = 0; i < 3; ++i) {
        match.place("holder" + std::to_string(i), -13750, 1200 + 400 * i, UnitType::ELITE_MAIN_BATTLE_TANK, 0);
        match.place("second" + std::to_string(i), -13800, 1210 + 400 * i, UnitType::ELITE_MAIN_BATTLE_TANK, 0);
    }
    match.place("challenger", -13100, 1600, UnitType::MASS_SWARM_TANK, 1);
    const auto move = [](std::string name, int side, int x, int y) {
        return [=](Match& g) {
            const auto ids = g.named({name});
            return !ids.empty() && g.sim().issue_move_commands(ids, g.side(side), m(x), m(y), m(10)) > 0;
        };
    };
    match.at(1, "challenger takes the middle point", move("challenger", 1, -13600, 1600));
    for (int i = 0; i < 3; ++i) {
        match.at(150 + 40 * static_cast<std::uint32_t>(i), "holder to its point", move("holder" + std::to_string(i), 0, -13600, 1200 + 400 * i));
    }
    match.at(300, "support to the middle", move("second1", 0, -13590, 1590));
    match.at(700, "holder 0 leaves", move("holder0", 0, -13900, 1200));
    match.at(900, "holder 0 comes back", move("holder0", 0, -13600, 1200));
}

std::vector<Plan> plans() {
    return {
        {"ground_combat", 1800, 50, broken_strait(11), ground_combat_opening},
        {"control_points", 1800, 50, broken_strait(12), control_point_opening},
        {"logistics_and_construction", 9000, 100, broken_strait(13), logistics_opening},
        {"ai_against_idle_turtle", 6000, 100, broken_strait(14, "turtle", "hard"), [](Match&) {}},
        {"ai_against_ai_balanced_swarm", 24000, 200, broken_strait(1), [](Match& g) { ai_against_ai(g, "swarm", "normal"); }},
        {"ai_against_ai_tech_turtle", 12000, 200, broken_strait(2024, "tech", "hard"),
         [](Match& g) { ai_against_ai(g, "turtle", "hard"); }},
    };
}

// What must have happened in at least one match, or nothing is recorded.
const char* const kRequired[] = {
    "port.changed_hands", "power.station_changed_hands", "power.line_changed_hands", "power.line_cut", "power.line_repaired",
    "control_point.changed_state", "reinforcement.requested", "reinforcement.arrived",
    "delivery.ordered.air", "delivery.ended.air", "delivery.ordered.road", "delivery.ended.road", "delivery.ordered.rail",
    "delivery.ended.rail", "delivery.ordered.sea", "delivery.ended.sea", "delivery.ordered.paradrop", "delivery.ended.paradrop",
    "delivery.ordered.warship", "delivery.ended.warship",
    "fuel.shipment_sent.air", "fuel.shipment_ended.air", "fuel.shipment_sent.sea", "fuel.shipment_ended.sea",
    "fuel.depot_changed_hands", "economy.material_site_changed_hands",
    "engineer.build_placed", "road.completed", "construction.airfield_working", "construction.forward_base_working",
    "recon.flight", "air.ferry_landed", "air.landed", "air.sortie_home",
    "naval.vessel_ticks_under_way", "ground.unit_ticks_under_way", "combat.events", "combat.units_gone", "match.decided",
    "command.move.side0", "command.move.side1", "command.attack.side0", "command.attack.side1", "command.stop.side0",
    "command.build.side0", "command.build.side1", "command.harvest.side0", "command.return.side0", "command.defend.side1",
    "command.patrol.side0", "command.install.side0", "command.queue_unit.side0", "command.queue_road.side0",
    "command.destroy_site.side0", "command.select_zone.side0", "command.request_reinforcement.side0",
    "command.engineer_build.side0",
};

// ---------------------------------------------------------------------------- recording and comparing

std::string hex(std::uint64_t value) {
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(value));
    return text;
}

// One line of the recording and the tick it speaks for.
struct Line {
    std::string text;
    std::uint32_t tick = 0;
};

// Where the lines of a run go: into a new recording, or against the old one as they are made, so a
// difference stops the run at the first checkpoint that shows it.
class Sink {
public:
    explicit Sink(const std::vector<std::string>* expected) : expected_(expected) {}
    // False when the line differs from the recording; problem() then says how.
    bool line(const std::string& scenario, const std::string& text, std::uint32_t tick, bool is_state) {
        produced_.push_back(text);
        if (!expected_) return true;
        const std::size_t at = produced_.size() - 1;
        const std::string recorded = at < expected_->size() ? (*expected_)[at] : std::string("(the file ends here)");
        if (recorded == text) return true;
        std::ostringstream out;
        out << "MISMATCH in scenario '" << scenario << "'";
        if (is_state) out << ", first differing tick " << tick;
        else out << " after tick " << tick << " (every recorded hash up to here matches; the line below differs)";
        out << " (line " << at + 1 << " of the file)\n  recorded: " << recorded << "\n  produced: " << text;
        problem_ = out.str();
        return false;
    }
    const std::string& problem() const { return problem_; }
    std::size_t lines() const { return produced_.size(); }
    std::string text() const {
        std::string all;
        for (const auto& produced : produced_) all += produced + "\n";
        return all;
    }

private:
    const std::vector<std::string>* expected_;
    std::vector<std::string> produced_;
    std::string problem_;
};

struct Settings {
    std::uint32_t every_override = 0;
    std::uint32_t reload_every = 0;
    bool verbose = false;
};

// Saves the match, loads the save into a new Simulation and hands the match over to it. The second
// AI is the golden's own, not the simulation's, so its memory is carried across here.
void reload(const std::string& scenario, Match& match) {
    const std::vector<std::uint8_t> save = save_to_bytes(match.sim());
    auto loaded = std::make_unique<Simulation>();
    if (const std::string problem = load_from_bytes(*loaded, save); !problem.empty()) {
        throw std::runtime_error(scenario + ": the save made at tick " + std::to_string(match.sim().simulation_tick()) +
                                 " does not load: " + problem);
    }
    std::unique_ptr<AIManager> second;
    if (match.second_ai) {
        second = std::make_unique<AIManager>();
        second->set_player(&test_access(*loaded).ai_player());
        second->state() = match.second_ai->state();
    }
    match.second_ai = std::move(second);
    match.world = std::move(loaded);
    match.probe.resume(match.sim());
}

// Plays one match, handing each line to the sink. False at the first line the sink refuses.
bool play(const Plan& plan, Sink& sink, const Settings& settings, Counts& totals, Counts* counts_out) {
    auto match = std::make_unique<Match>();
    match->setup = plan.setup;
    match->verbose = settings.verbose;
    Simulation* s = &match->sim();
    if (const std::string problem = content::start_world(*s, plan.setup); !problem.empty()) {
        throw std::runtime_error(plan.name + ": " + problem);
    }
    plan.opening(*match);
    std::stable_sort(match->script.begin(), match->script.end(),
                     [](const Scripted& a, const Scripted& b) { return a.tick < b.tick; });
    const std::uint32_t every = settings.every_override ? settings.every_override : plan.every;
    match->probe.start(*s);
    if (!sink.line(plan.name, "  0 " + hex(s->full_state_hash()), 0, true)) return false;
    std::size_t next = 0;
    std::set<std::string> reached;
    while (s->simulation_tick() < plan.ticks && s->match_result() == -1) {
        while (next < match->script.size() && match->script[next].tick <= s->simulation_tick()) {
            const Scripted& order = match->script[next++];
            const bool taken = order.give(*match);
            match->probe.add(taken ? "script.orders_taken" : "script.orders_refused");
            if (!taken && settings.verbose) {
                std::cerr << plan.name << " tick " << order.tick << ": refused: " << order.what
                          << " [" << s->fuel_supply_reason(match->side(0)) << "]\n";
            }
        }
        s->step();
        if (match->second_ai) match->second_ai->update();
        match->probe.after_tick(*s);
        const std::uint32_t tick = s->simulation_tick();
        if (settings.reload_every != 0 && tick % settings.reload_every == 0) {
            reload(plan.name, *match);
            s = &match->sim();
        }
        if (settings.verbose) {
            for (const auto& [name, value] : match->probe.counts()) {
                if (reached.insert(name).second) std::cerr << plan.name << " tick " << tick << ": first " << name << "\n";
            }
        }
        if (tick % every == 0 && !sink.line(plan.name, "  " + std::to_string(tick) + " " + hex(s->full_state_hash()), tick, true)) {
            return false;
        }
    }
    const std::uint32_t tick = s->simulation_tick();
    const std::string final_line = "  final tick=" + std::to_string(tick) + " entities=" + std::to_string(s->entity_count()) +
        " result=" + std::to_string(s->match_result()) + " commands=" + std::to_string(s->command_log().size()) +
        " hash=" + hex(s->full_state_hash());
    if (!sink.line(plan.name, final_line, tick, true)) return false;
    for (const auto& [name, value] : match->probe.counts()) {
        totals[name] += value;
        if (!sink.line(plan.name, "  count " + name + " " + std::to_string(value), tick, false)) return false;
    }
    if (counts_out) *counts_out = match->probe.counts();
    return true;
}

std::string content_hash_of(const ReplaySetup& setup) {
    ScenarioDefinition scenario;
    if (const std::string problem = content::load_match_scenario(setup, scenario); !problem.empty()) {
        throw std::runtime_error(problem);
    }
    return content::to_hex(content::match_content_hash(scenario));
}

std::string scenario_header(const Plan& plan) {
    std::ostringstream out;
    out << "scenario " << plan.name << " ticks=" << plan.ticks << " every=" << plan.every << " seed=" << plan.setup.seed
        << " km=" << plan.setup.map_size_km << " content=" << content_hash_of(plan.setup);
    return out.str();
}

const char* const kHowToRecord =
    "\nThe simulation, the data or the scripted matches changed. If two builds of the same sources disagree,\n"
    "that is a determinism bug: fix the code. If the change is intended (a rule or data change), record\n"
    "again from the repository root with\n"
    "    mow_scripted_golden --record\n"
    "and commit tests/golden/scripted_match.hashes TOGETHER WITH the change that caused it, saying why in\n"
    "the message. To find the exact tick two builds part, run each with\n"
    "    mow_scripted_golden --print --scenario <name> --every 1\n"
    "and compare the output.";

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> lines;
    std::string line;
    std::istringstream in(text);
    while (std::getline(in, line)) {
        // The file is checked in with LF (.gitattributes); a CRLF copy compares the same.
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    return lines;
}

int run(int argc, char** argv) {
    bool record = false, print = false, coverage = false;
    std::string only;
    std::filesystem::path path = kDefaultPath;
    Settings settings;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--record") record = true;
        else if (argument == "--print") print = true;
        else if (argument == "--coverage") coverage = true;
        else if (argument == "--verbose") settings.verbose = true;
        else if (argument == "--file" && i + 1 < argc) path = argv[++i];
        else if (argument == "--scenario" && i + 1 < argc) only = argv[++i];
        else if (argument == "--every" && i + 1 < argc) settings.every_override = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        else if (argument == "--reload-every" && i + 1 < argc) settings.reload_every = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        else {
            std::cerr << "scripted_golden: unknown or incomplete argument " << argument << "\n";
            return 1;
        }
    }
    if ((!only.empty() || settings.every_override != 0) && !print) {
        std::cerr << "scripted_golden: --scenario and --every are for --print; the golden is always every match\n";
        return 1;
    }
    if (record && settings.reload_every != 0) {
        std::cerr << "scripted_golden: a recording is made by a match that was never reloaded; leave out --reload-every\n";
        return 1;
    }
    content::install_file_host_io();

    if (print) {
        if (record) {
            std::cerr << "scripted_golden: --print writes nothing; leave out --record\n";
            return 1;
        }
        bool found = false;
        for (const Plan& plan : plans()) {
            if (!only.empty() && plan.name != only) continue;
            found = true;
            std::cout << scenario_header(plan) << "\n";
            Sink sink(nullptr);
            Counts totals;
            play(plan, sink, settings, totals, nullptr);
            std::cout << sink.text();
        }
        if (!found) {
            std::cerr << "scripted_golden: no scenario called " << only << "\n";
            return 1;
        }
        return 0;
    }

    std::vector<std::string> expected;
    if (!record) {
        std::ifstream in(path, std::ios::binary);
        if (!in) {
            std::cout << "scripted_golden: there is no recording at " << path.string()
                      << " (run from the repository root). A missing golden is a failure." << kHowToRecord << "\n";
            return 1;
        }
        expected = lines_of(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
    }
    Sink sink(record ? nullptr : &expected);
    const auto fail = [&]() {
        std::cout << "scripted_golden: " << sink.problem() << kHowToRecord << "\n";
        return 1;
    };

    for (const std::string& text : {
             std::string("# Cross-platform golden: Simulation::full_state_hash() through scripted, seeded Broken Strait matches."),
             std::string("# One file for every compiler and system. Written by mow_scripted_golden --record; do not edit by hand."),
             std::string("# A new recording is committed together with the rule or data change that caused it.")}) {
        if (!sink.line("(header)", text, 0, false)) return fail();
    }
    if (!sink.line("(header)", "format " + std::to_string(kFormat), 0, false)) return fail();
    {
        ReplaySetup shipped;
        shipped.scenario_id = "broken_strait";
        const std::string text = "content-hash " + content_hash_of(shipped);
        if (!sink.line("(header: the data differs from the data the golden was recorded with)", text, 0, false)) return fail();
    }

    Counts totals;
    for (const Plan& plan : plans()) {
        if (!sink.line(plan.name, scenario_header(plan), 0, false)) return fail();
        Counts counts;
        if (!play(plan, sink, settings, totals, &counts)) return fail();
        if (coverage) {
            std::cout << plan.name << ":\n";
            for (const auto& [name, value] : counts) std::cout << "  " << name << " " << value << "\n";
        }
    }

    std::vector<std::string> missing;
    for (const char* name : kRequired) {
        if (totals[name] == 0) missing.push_back(name);
    }
    if (!missing.empty()) {
        std::cout << "scripted_golden: the matches no longer reach everything they are there to cover:\n";
        for (const auto& name : missing) std::cout << "  never happened: " << name << "\n";
        if (record) std::cout << "nothing was recorded\n";
        return 1;
    }

    if (record) {
        if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << sink.text();
        out.flush();
        if (!out) {
            std::cerr << "scripted_golden: could not write " << path.string() << "\n";
            return 1;
        }
        std::cout << "scripted_golden: recorded " << path.string() << " (" << sink.lines() << " lines)\n";
        return 0;
    }
    if (sink.lines() != expected.size()) {
        std::cout << "scripted_golden: MISMATCH: the recording has " << expected.size() << " lines and this run produced "
                  << sink.lines() << kHowToRecord << "\n";
        return 1;
    }
    std::cout << "scripted_golden: MATCH (" << plans().size() << " matches, " << sink.lines() << " lines)\n";
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << "scripted_golden: error: " << error.what() << "\n";
        return 1;
    }
}
