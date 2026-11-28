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
    logistics_manager_.set_component_manager(&component_manager_);

    ai_manager_ = std::make_unique<AIManager>();
    ai_manager_->set_simulation(this);
}

Simulation::~Simulation() {
    if (network_) network_->simulation_destroyed();
}

void Simulation::start() {
    // Reset simulation state for fresh world
    clear_entities();
    events_.combat.clear();
    for (auto& events : events_.radio) events.clear();
    events_.air_threats = {};
    running_ = true;
    tick_ = 0;

    // Reset subsystems
    grids_.ground.clear_cache();
    logistics_manager_.reset();
    combat_manager_.reset();
    production_manager_.reset();
    if (network_) network_->reset();
    ai_manager_->reset();
    command_manager_.clear();
    command_log_.clear();
    ai_enabled_ = true;
    intelligence_tracking_ = false;
    ai_manager_->restore_default_doctrine();
    match_record_.clear();
    playback_.orders.clear();
    playback_.cursor = 0;
    territorial_control_.reset();
    control_point_battle_.reset();
    reinforcement_delivery_.reset();
    transport_.by_transport = false;
    fuel_.ground_burn = false;
    fuel_.starved.fill(0);
    transport_.has_landing_zone.fill(false);
    transport_.inbound.clear();
    transport_.routes = {};
    transport_.next_order_id = 1;
    transport_.paradrop_sequence = 0;
    transport_.paradrops_lost.fill(0);
    transport_.ships_lost.fill(0);
    port_network_.reset();
    road_network_.reset();
    power_grid_.reset();
    power_work_.tasks.clear();
    power_work_.notices.fill({});
    sites_.claims.clear();
    fuel_.captures.clear();
    sites_.captures.clear();
    fuel_.shipments.clear();
    fuel_.reasons.fill({});
    match_.player_post = match_.enemy_post = INVALID_ENTITY;
    match_.result = -1;
    match_.victory_reason = 0;
    match_.key_sites.clear();
    match_.key_sites_required = 0;
    match_.key_site_hold_ticks_required = 0;
    match_.key_sites_held.fill(0);
    match_.key_site_hold_ticks.fill(0);
    sight_.sources.clear();
    sight_.active = false;
    sight_.intel.clear();
    for (auto& contacts : sight_.radar_contacts) contacts.clear();
    orders_.recon_flights.clear();
    for (auto& log : sight_.sightings) log.clear();
    grids_.ground.clear_traversal_costs();
    grids_.naval.clear_traversal_costs();
}

void Simulation::stop() {
    running_ = false;
}

void Simulation::reset() {
    // Reset everything for fresh world
    if (running_) {
        stop();
    }
    start();
}

void Simulation::clear_entities() {
    orders_.move_targets.clear();
    orders_.queued_moves.clear();
    orders_.patrol_orders.clear();
    orders_.ferry_flights.clear();
    orders_.air_orbits.clear();
    orders_.pending_builds.clear();
    layout_ = LayoutState{};
    world_summary_ = WorldSummary{};
    delivery_rule_ = DeliveryRule{};
    orders_.placed_builds.clear();
    component_manager_.cleanup_all();
    spatial_grid_.clear();
    entity_manager_.clear();
    roster_.counts.fill(0);
}

// Exactly one 50 ms simulation tick. This is the tick entry point: the order of
// systems is a gameplay rule (schedule.cpp). Turning frame time into calls to this
// is the frame clock's job (src/bridge/frame_clock.hpp), not the simulation's.
void Simulation::step() {
    if (!running_) return;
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
        case SystemId::AdvanceTick: tick_++; break;
        case SystemId::ReceivePackets: if (network_) network_->receive_packets(); break;
        case SystemId::FeedPlayback: playback::playback_system(playback_, command_manager_, tick_); break;
        case SystemId::ProcessNetworkCommands: process_network_commands(); break;
        case SystemId::ProcessCommands: process_commands(); break;
        case SystemId::ContactGrid: movement::contact_grid_system(contacts_, component_manager_, entity_manager_, tick_); break;
        case SystemId::Movement:
            movement::movement_system({movement_world(), entity_manager_, spatial_grid_, terrain_, production_manager_,
                                       fuel_, contacts_});
            break;
        case SystemId::Separation:
            movement::separation_system({movement_world(), entity_manager_, spatial_grid_, terrain_, map_view()});
            break;
        case SystemId::EngineerBuilds:
            construction::engineer_build_system({{movement_world()}, production_manager_, sites_, site_view(),
                                                 transport_order_world()});
            break;
        case SystemId::Combat:
            combat::combat_system({combat_manager_, spatial_grid_, component_manager_, entity_manager_, sight_, observers_});
            break;
        case SystemId::Casualties: combat::casualty_system(removal_world()); break;
        case SystemId::Roads: environment::road_system(road_network_, grids_.ground); break;
        case SystemId::Territory: territorial_control_.update(); break;
        case SystemId::ControlPoints: territory::control_point_system(control_point_battle_, component_manager_, entity_manager_); break;
        case SystemId::Reinforcements:
            transport::reinforcement_system({delivery_rule_, reinforcement_delivery_, territorial_control_, grids_, spawn_world()});
            break;
        case SystemId::SiteCaptures:
            economy::site_capture_system({sites_, production_manager_, component_manager_, orders_});
            break;
        case SystemId::FuelDepotCaptures:
            economy::fuel_depot_capture_system({fuel_, production_manager_, component_manager_, orders_, radio_event_world()});
            break;
        case SystemId::FuelShipments:
            economy::fuel_shipment_system({fuel_, transport_, port_network_, territorial_control_, production_manager_,
                                           removal_world()});
            break;
        case SystemId::PowerWork:
            environment::power_work_system({power_grid_, power_work_, component_manager_, production_manager_, orders_});
            break;
        case SystemId::PowerGrid: environment::power_grid_system(power_grid_, production_manager_); break;
        case SystemId::PortControl: environment::port_control_system(port_network_, component_manager_, entity_manager_); break;
        case SystemId::PortRepairs:
            environment::port_repair_system({port_network_, component_manager_, entity_manager_, production_manager_});
            break;
        case SystemId::PortFacilities:
            environment::port_facility_system({port_network_, entity_manager_, component_manager_, spatial_grid_, terrain_,
                                               removal_world()});
            break;
        case SystemId::ReconFlights: air::recon_flight_system({movement_world(), removal_world(), tick_}); break;
        case SystemId::FerryFlights:
            air::ferry_flight_system({movement_world(), terrain_, spatial_grid_, removal_world()});
            break;
        case SystemId::AirDiscipline: air::air_discipline_system({movement_world(), entity_manager_}); break;
        case SystemId::MatchResult:
            matchflow::match_result_system({match_, component_manager_, production_manager_, sites_, fuel_});
            break;
        case SystemId::VisionRefresh: fog::vision_refresh_system(vision_refresh_world()); break;
        case SystemId::PlayerIntelligence:
            if (intelligence_tracking_)
                fog::player_intelligence_system(logistics_manager_, sight_view(), intelligence_observer_, tick_);
            break;
        case SystemId::ReturnLegs: air::return_leg_system({component_manager_, entity_manager_, logistics_manager_}); break;
        case SystemId::Logistics: logistics_manager_.update_all(); break;
        case SystemId::SafeReturnCheck:
            // In the allocator's order, which is the order the lookups fill their caches in.
            for (const EntityId plane : component_manager_.view<Aircraft>(entity_manager_.get_entities()))
                logistics_manager_.is_safe_return(plane, grids_.ground);
            break;
        case SystemId::GroundedAircraft:
            air::grounded_aircraft_system(component_manager_, entity_manager_, spatial_grid_);
            break;
        case SystemId::AircraftCrashes: air::aircraft_crash_system(removal_world()); break;
        case SystemId::UnitSlots:
            economy::unit_slot_system({roster_, component_manager_, entity_manager_, reinforcement_delivery_, transport_,
                                       production_manager_});
            break;
        case SystemId::Production: production_manager_.update_all(); break;
        // Needs the whole Simulation: RequisitionManager asks it which orders could be carried out.
        case SystemId::Requisition: requisition_manager_.update(production_manager_, *this); break;
        case SystemId::Harvest: economy::harvest_system(production_manager_, component_manager_, entity_manager_); break;
        case SystemId::Construction:
            construction::construction_system({production_manager_, sites_, terrain_, sight_, power_grid_, territorial_control_,
                                               spawn_world(), movement_world()});
            break;
        case SystemId::Deliveries: transport::delivery_system(delivery_system_world()); break;
        case SystemId::Ai: if (ai_enabled_) ai_manager_->update(); break;
        case SystemId::MatchRecord: matchflow::match_record_system(match_record_, sight_, match_digest_view()); break;
        case SystemId::NetworkUpdate: if (network_) network_->end_tick(); break;
    }
}

// ===== Faction Initialization =====

}  // namespace rts
