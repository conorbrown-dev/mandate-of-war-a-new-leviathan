// The simulation's own life: made, started, stopped and stepped. step() walks the schedule and
// run_system hands each system the part of the world it works on.
#include "simulation/simulation.hpp"

#include <memory>

#include "combat/casualty_system.hpp"
#include "combat/combat_system.hpp"
#include "ecs/components/aircraft.hpp"
#include "economy/fuel_depot_capture_system.hpp"
#include "economy/fuel_shipment_system.hpp"
#include "economy/harvest_system.hpp"
#include "economy/site_capture_system.hpp"
#include "economy/unit_slot_system.hpp"
#include "environment/port_control_system.hpp"
#include "environment/port_facility_system.hpp"
#include "environment/port_repair_system.hpp"
#include "environment/power_grid_system.hpp"
#include "environment/power_work_system.hpp"
#include "fog_of_war/player_intelligence_system.hpp"
#include "logistics/air_discipline_system.hpp"
#include "logistics/aircraft_crash_system.hpp"
#include "logistics/ferry_flight_system.hpp"
#include "logistics/grounded_aircraft_system.hpp"
#include "logistics/recon_flight_system.hpp"
#include "logistics/return_leg_system.hpp"
#include "match/match_record_system.hpp"
#include "match/match_result_system.hpp"
#include "movement/contact_grid_system.hpp"
#include "movement/movement_system.hpp"
#include "movement/separation_system.hpp"
#include "production/construction_system.hpp"
#include "production/engineer_build_system.hpp"
#include "simulation/playback_system.hpp"
#include "territory/control_point_system.hpp"
#include "transport/reinforcement_system.hpp"

namespace rts {

Simulation* runtime_simulation() {
    static Simulation sim;
    return &sim;
}

Simulation::Simulation() {
    combat_manager_.set_event_sink([this](CombatEventKind kind, EntityId entity, Fixed vx, Fixed vy) {
        presentation::record_combat_event(combat_event_world(), kind, entity, vx, vy);
    });
    logistics_manager_.set_component_manager(&world_.components);

    ai_manager_ = std::make_unique<AIManager>(world_.ai);
    ai_manager_->set_simulation(this);
}

Simulation::~Simulation() {
    if (network_) network_->simulation_destroyed();
}

void Simulation::start() {
    // Reset simulation state for fresh world
    clear_entities();
    world_.events.combat.clear();
    for (auto& events : world_.events.radio) events.clear();
    world_.events.air_threats = {};
    world_.run.running = true;
    world_.run.tick = 0;

    // Reset subsystems
    world_.grids.ground.clear_cache();
    logistics_manager_.reset();
    combat_manager_.reset();
    production_manager_.reset();
    if (network_) network_->reset();
    ai_manager_->reset();
    world_.commands.clear();
    world_.command_log.clear();
    world_.run.ai_enabled = true;
    world_.run.intelligence_tracking = false;
    ai_manager_->restore_default_doctrine();
    world_.match_record.clear();
    world_.playback.orders.clear();
    world_.playback.cursor = 0;
    world_.territory.reset();
    world_.control_points.reset();
    world_.reinforcement_delivery.reset();
    world_.transport.by_transport = false;
    world_.fuel.ground_burn = false;
    world_.fuel.starved.fill(0);
    world_.transport.has_landing_zone.fill(false);
    world_.transport.inbound.clear();
    world_.transport.routes = {};
    world_.transport.next_order_id = 1;
    world_.transport.paradrop_sequence = 0;
    world_.transport.paradrops_lost.fill(0);
    world_.transport.ships_lost.fill(0);
    world_.ports.reset();
    world_.roads.reset();
    world_.power_grid.reset();
    world_.power_work.tasks.clear();
    world_.power_work.notices.fill({});
    world_.sites.claims.clear();
    world_.fuel.captures.clear();
    world_.sites.captures.clear();
    world_.fuel.shipments.clear();
    world_.fuel.reasons.fill({});
    world_.match.player_post = world_.match.enemy_post = INVALID_ENTITY;
    world_.match.result = -1;
    world_.match.victory_reason = 0;
    world_.match.key_sites.clear();
    world_.match.key_sites_required = 0;
    world_.match.key_site_hold_ticks_required = 0;
    world_.match.key_sites_held.fill(0);
    world_.match.key_site_hold_ticks.fill(0);
    world_.sight.sources.clear();
    world_.sight.active = false;
    world_.sight.intel.clear();
    for (auto& contacts : world_.sight.radar_contacts) contacts.clear();
    for (auto& log : world_.sight.sightings) log.clear();
    world_.grids.ground.clear_traversal_costs();
    world_.grids.naval.clear_traversal_costs();
}

void Simulation::stop() {
    world_.run.running = false;
}

void Simulation::reset() {
    // Reset everything for fresh world
    if (world_.run.running) {
        stop();
    }
    start();
}

void Simulation::clear_entities() {
    world_.layout = LayoutState{};
    world_.summary = WorldSummary{};
    world_.delivery_rule = DeliveryRule{};
    world_.build_log.placed.clear();
    world_.components.cleanup_all();   // every component, orders and all
    world_.spatial.clear();
    world_.entities.clear();
    world_.roster.counts.fill(0);
}

// Exactly one 50 ms simulation tick. This is the tick entry point: the order of
// systems is a gameplay rule (schedule.cpp). Turning frame time into calls to this
// is the frame clock's job (src/bridge/frame_clock.hpp), not the simulation's.
void Simulation::step() {
    if (!world_.run.running) return;
    run_tick_schedule([this](SystemId id) {
        if (system_observer_) system_observer_(id);
        run_system(id);
    });
    if (tick_observer_) tick_observer_(*this);
}

// The code behind each id in the schedule (schedule.cpp). Listing the ids here
// with no default means the compiler flags a system that has no code.
void Simulation::run_system(SystemId id) {
    switch (id) {
        case SystemId::AdvanceTick: world_.run.tick++; break;
        case SystemId::ReceivePackets: if (network_) network_->receive_packets(); break;
        case SystemId::FeedPlayback: playback::playback_system(world_.playback, world_.commands, world_.run.tick); break;
        case SystemId::ProcessNetworkCommands: process_network_commands(); break;
        case SystemId::ProcessCommands: process_commands(); break;
        case SystemId::ContactGrid: movement::contact_grid_system(world_.contacts, world_.components, world_.entities, world_.run.tick); break;
        case SystemId::Movement:
            movement::movement_system({movement_world(), world_.entities, world_.spatial, world_.terrain, production_manager_,
                                       world_.fuel, world_.contacts});
            break;
        case SystemId::Separation:
            movement::separation_system({movement_world(), world_.entities, world_.spatial, world_.terrain, map_view()});
            break;
        case SystemId::EngineerBuilds:
            construction::engineer_build_system({{movement_world()}, production_manager_, world_.sites, site_view(),
                                                 transport_order_world(), world_.build_log});
            break;
        case SystemId::Combat:
            combat::combat_system({combat_manager_, world_.spatial, world_.components, world_.entities, world_.sight, world_.observers});
            break;
        case SystemId::Casualties: combat::casualty_system(removal_world()); break;
        case SystemId::Roads: environment::road_system(world_.roads, world_.grids.ground); break;
        case SystemId::Territory: world_.territory.update(); break;
        case SystemId::ControlPoints: territory::control_point_system(world_.control_points, world_.components, world_.entities); break;
        case SystemId::Reinforcements:
            transport::reinforcement_system({world_.delivery_rule, world_.reinforcement_delivery, world_.territory, world_.grids, spawn_world()});
            break;
        case SystemId::SiteCaptures:
            economy::site_capture_system({world_.sites, production_manager_, world_.components});
            break;
        case SystemId::FuelDepotCaptures:
            economy::fuel_depot_capture_system({world_.fuel, production_manager_, world_.components, radio_event_world()});
            break;
        case SystemId::FuelShipments:
            economy::fuel_shipment_system({world_.fuel, world_.transport, world_.ports, world_.territory, production_manager_,
                                           removal_world()});
            break;
        case SystemId::PowerWork:
            environment::power_work_system({world_.power_grid, world_.power_work, world_.components, production_manager_});
            break;
        case SystemId::PowerGrid: environment::power_grid_system(world_.power_grid, production_manager_); break;
        case SystemId::PortControl: environment::port_control_system(world_.ports, world_.components, world_.entities); break;
        case SystemId::PortRepairs:
            environment::port_repair_system({world_.ports, world_.components, world_.entities, production_manager_});
            break;
        case SystemId::PortFacilities:
            environment::port_facility_system({world_.ports, world_.entities, world_.components, world_.spatial, world_.terrain,
                                               removal_world()});
            break;
        case SystemId::ReconFlights: air::recon_flight_system({movement_world(), removal_world(), world_.run.tick}); break;
        case SystemId::FerryFlights:
            air::ferry_flight_system({movement_world(), world_.terrain, world_.spatial, removal_world()});
            break;
        case SystemId::AirDiscipline: air::air_discipline_system({movement_world(), world_.entities}); break;
        case SystemId::MatchResult:
            matchflow::match_result_system({world_.match, world_.components, production_manager_, world_.sites, world_.fuel});
            break;
        case SystemId::VisionRefresh: fog::vision_refresh_system(vision_refresh_world()); break;
        case SystemId::PlayerIntelligence:
            if (world_.run.intelligence_tracking)
                fog::player_intelligence_system(logistics_manager_, sight_view(), world_.run.intelligence_observer, world_.run.tick);
            break;
        case SystemId::ReturnLegs: air::return_leg_system({world_.components, world_.entities, logistics_manager_}); break;
        case SystemId::Logistics: logistics_manager_.update_all(); break;
        case SystemId::SafeReturnCheck:
            // In the allocator's order, which is the order the lookups fill their caches in.
            for (const EntityId plane : world_.components.view<Aircraft>(world_.entities.get_entities()))
                logistics_manager_.is_safe_return(plane, world_.grids.ground);
            break;
        case SystemId::GroundedAircraft:
            air::grounded_aircraft_system(world_.components, world_.entities, world_.spatial);
            break;
        case SystemId::AircraftCrashes: air::aircraft_crash_system(removal_world()); break;
        case SystemId::UnitSlots:
            economy::unit_slot_system({world_.roster, world_.components, world_.entities, world_.reinforcement_delivery, world_.transport,
                                       production_manager_});
            break;
        case SystemId::Production: production_manager_.update_all(); break;
        // Needs the whole Simulation: RequisitionManager asks it which orders could be carried out.
        case SystemId::Requisition: requisition_manager_.update(production_manager_, *this); break;
        case SystemId::Harvest: economy::harvest_system(production_manager_, world_.components, world_.entities); break;
        case SystemId::Construction:
            construction::construction_system({production_manager_, world_.sites, world_.terrain, world_.sight, world_.power_grid, world_.territory,
                                               spawn_world(), movement_world()});
            break;
        case SystemId::Deliveries: transport::delivery_system(delivery_system_world()); break;
        case SystemId::Ai: if (world_.run.ai_enabled) ai_manager_->update(); break;
        case SystemId::MatchRecord: matchflow::match_record_system(world_.match_record, world_.sight, match_digest_view()); break;
        case SystemId::NetworkUpdate: if (network_) network_->end_tick(); break;
    }
}

// ===== Faction Initialization =====

}  // namespace rts
