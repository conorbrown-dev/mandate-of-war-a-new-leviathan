#include <unordered_map>
#include "mow/sim/hash.hpp"
#include <set>
#include "combat/air_domain.hpp"
#include <algorithm>
#include <numbers>
#include <cmath>
#include <cstdarg>
#include <cstring>
#include "util/host_io.hpp"

#include "simulation/simulation.hpp"
#include "combat/legacy_timing.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/movement_tuning.hpp"
#include "network/types.hpp"
#include "network/buffer.hpp"
#include "network/serializer.hpp"
#include "economy_api.h"
#include "ecs/components/factions.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/weapon.hpp"
#include "ecs/components/resources.hpp"

namespace rts {

namespace {

} // namespace

static Simulation* get_simulation() {
    static Simulation sim;
    return &sim;
}

Simulation* runtime_simulation() { return get_simulation(); }

Simulation::Simulation() {
    combat_manager_.set_event_sink([this](CombatEventKind kind, EntityId entity, float vx, float vy) {
        record_combat_event(kind, entity, vx, vy);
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
    combat_events_.clear();
    for (auto& events : radio_events_) events.clear();
    air_threats_ = {};
    running_ = true;
    tick_ = 0;

    // Reset subsystems
    pathfinding_.clear_cache();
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
    playback_.clear();
    playback_cursor_ = 0;
    territorial_control_.reset();
    control_point_battle_.reset();
    reinforcement_delivery_.reset();
    forces_by_transport_ = false;
    ground_fuel_burn_ = false;
    fuel_starved_.fill(0);
    has_landing_zone_.fill(false);
    inbound_forces_.clear();
    transport_routes_ = {};
    next_transport_order_id_ = 1;
    paradrop_sequence_ = 0;
    paradrops_lost_.fill(0);
    ships_lost_.fill(0);
    port_network_.reset();
    road_network_.reset();
    power_grid_.reset();
    power_tasks_.clear();
    power_notices_.fill({});
    site_claims_.clear();
    fuel_captures_.clear();
    site_captures_.clear();
    fuel_shipments_.clear();
    fuel_supply_reasons_.fill({});
    match_player_post_ = match_enemy_post_ = INVALID_ENTITY;
    match_result_ = -1;
    match_victory_reason_ = 0;
    key_site_victory_sites_.clear();
    key_sites_required_ = 0;
    key_site_hold_ticks_required_ = 0;
    key_sites_held_.fill(0);
    key_site_hold_ticks_.fill(0);
    vision_sources_.clear();
    vision_active_ = false;
    intel_map_.clear();
    for (auto& contacts : radar_contacts_) contacts.clear();
    orders_.recon_flights.clear();
    for (auto& log : sightings_) log.clear();
    pathfinding_.clear_traversal_costs();
    naval_pathfinding_.clear_traversal_costs();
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
    unit_counts_.fill(0);
}

void Simulation::refresh_unit_counts() {
    unit_counts_.fill(0);
    for (const auto entity : component_manager_.entities_with<Faction, UnitData>(entity_manager_.get_entities())) {
        const auto index = static_cast<size_t>(component_manager_.get_component<Faction>(entity)->faction_id);
        const auto* health = component_manager_.get_component<Health>(entity);
        if (index < FACTION_COUNT && (!health || !health->is_dead)) ++unit_counts_[index];
    }
}

int Simulation::unit_count(FactionId faction_id) const {
    const auto index = static_cast<size_t>(faction_id);
    return index < FACTION_COUNT ? unit_counts_[index] : 0;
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
    constexpr float delta_ms = kTickMilliseconds;
    switch (id) {
        case SystemId::AdvanceTick: tick_++; break;
        case SystemId::ReceivePackets: if (network_) network_->receive_packets(); break;
        case SystemId::FeedPlayback: feed_playback(); break;
        case SystemId::ProcessNetworkCommands: process_network_commands(); break;
        case SystemId::ProcessCommands: process_commands(); break;
        case SystemId::Prediction: prediction_phase(delta_ms); break;
        case SystemId::EngineerBuilds: update_engineer_builds(); break;
        case SystemId::Combat: combat_phase(delta_ms); break;
        case SystemId::Roads: update_roads(delta_ms); break;
        case SystemId::Territory: territorial_control_.update(delta_ms); break;
        case SystemId::ControlPoints: update_control_points(delta_ms); break;
        case SystemId::Reinforcements: update_reinforcements(delta_ms); break;
        case SystemId::FuelSupply: update_fuel_supply(delta_ms); break;
        case SystemId::PowerGrid: update_power_grid(delta_ms); break;
        case SystemId::Ports: update_ports(delta_ms); break;
        case SystemId::ReconFlights: update_recon_flights(delta_ms); break;
        case SystemId::FerryFlights: update_ferry_flights(delta_ms); break;
        case SystemId::AirDiscipline: update_air_discipline(); break;
        case SystemId::MatchResult: update_match_result(); break;
        case SystemId::VisionRefresh: refresh_vision_when_due(); break;
        case SystemId::PlayerIntelligence: update_player_intelligence(); break;
        case SystemId::Logistics: logistics_phase(delta_ms); break;
        case SystemId::Economy: economy_phase(delta_ms); break;
        case SystemId::Ai: if (ai_enabled_) ai_manager_->update(delta_ms); break;
        case SystemId::MatchRecord: record_match_tick(); break;
        case SystemId::NetworkUpdate: if (network_) network_->update(delta_ms); break;
    }
}

SimulationState Simulation::get_state() const {
    SimulationState state;
    state.tick_number = tick_;
    state.timestamp_ms = static_cast<decltype(state.timestamp_ms)>(tick_) * kTickMilliseconds;
    
    const auto& entities = entity_manager_.get_entities();
    
    std::vector<EntityId> temp_entities;
    std::vector<float> temp_pos_x, temp_pos_y;
    std::vector<float> temp_vel_x, temp_vel_y;
    std::vector<float> temp_health_curr, temp_health_max;
    std::vector<uint8_t> temp_is_dead;
    
    temp_entities.reserve(entities.size());
    temp_pos_x.reserve(entities.size());
    temp_pos_y.reserve(entities.size());
    temp_vel_x.reserve(entities.size());
    temp_vel_y.reserve(entities.size());
    temp_health_curr.reserve(entities.size());
    temp_health_max.reserve(entities.size());
    temp_is_dead.reserve(entities.size());
    
    for (EntityId eid : entities) {
        auto* pos = component_manager_.get_component<Position>(eid);
        auto* vel = component_manager_.get_component<Velocity>(eid);
        auto* hp = component_manager_.get_component<Health>(eid);
        
        if (pos) {
            temp_entities.push_back(eid);
            temp_pos_x.push_back(pos->x);
            temp_pos_y.push_back(pos->y);
            
            if (vel) {
                temp_vel_x.push_back(vel->x);
                temp_vel_y.push_back(vel->y);
            } else {
                temp_vel_x.push_back(0.0f);
                temp_vel_y.push_back(0.0f);
            }
            
            if (hp) {
                temp_health_curr.push_back(hp->current);
                temp_health_max.push_back(hp->max);
                temp_is_dead.push_back(hp->is_dead ? 1 : 0);
            } else {
                temp_health_curr.push_back(0.0f);
                temp_health_max.push_back(0.0f);
                temp_is_dead.push_back(0);
            }
        }
    }
    
    std::vector<size_t> indices(temp_entities.size());
    for (size_t i = 0; i < indices.size(); ++i) {
        indices[i] = i;
    }
    
    std::sort(indices.begin(), indices.end(), 
        [&temp_entities](size_t a, size_t b) {
            return temp_entities[a] < temp_entities[b];
        });
    
    state.entity_ids.reserve(indices.size());
    state.positions_x.reserve(indices.size());
    state.positions_y.reserve(indices.size());
    state.velocities_x.reserve(indices.size());
    state.velocities_y.reserve(indices.size());
    state.health_current.reserve(indices.size());
    state.health_max.reserve(indices.size());
    state.is_dead.reserve(indices.size());
    
    for (size_t idx : indices) {
        state.entity_ids.push_back(temp_entities[idx]);
        state.positions_x.push_back(temp_pos_x[idx]);
        state.positions_y.push_back(temp_pos_y[idx]);
        state.velocities_x.push_back(temp_vel_x[idx]);
        state.velocities_y.push_back(temp_vel_y[idx]);
        state.health_current.push_back(temp_health_curr[idx]);
        state.health_max.push_back(temp_health_max[idx]);
        state.is_dead.push_back(temp_is_dead[idx]);
    }
    
    return state;
}

Entity Simulation::create_unit(float x, float y) {
    if (!std::isfinite(x) || !std::isfinite(y)) {
        return Entity{};
    }
    if (theater_water_rules_enabled_ && !is_land_position(x, y)) return Entity{};

    Entity entity = entity_manager_.create_entity();
    logistics_manager_.clear_intelligence_memory(entity.id);
    
    Position pos = {x, y, 0.0f};
    Velocity vel = {0.0f, 0.0f, 0.0f};
    Health hp = {100.0f, 100.0f};
    
    Material mat = {100.0f, 1000.0f, 0.0f};
    
    Faction faction = {FactionId::ELITE_PRECISION};
    
    Weapon wep = {10.0f, 100.0f, 1.0f, 0.0f, 200.0f, 0.5f, 0.0f, 0};
    
    component_manager_.add_component(entity.id, pos);
    component_manager_.add_component(entity.id, vel);
    component_manager_.add_component(entity.id, hp);
    component_manager_.add_component(entity.id, mat);
    component_manager_.add_component(entity.id, faction);
    component_manager_.add_component(entity.id, wep);
    
    spatial_grid_.insert(entity.id, x, y);
    
    return entity;
}

const Pathfinding& Simulation::navigation_for(EntityId entity) const {
    if (component_manager_.get_component<Aircraft>(entity)) return air_pathfinding_;
    if (component_manager_.get_component<NavalVessel>(entity)) return naval_pathfinding_;
    return pathfinding_;
}
Pathfinding& Simulation::navigation_for(EntityId entity) {
    return const_cast<Pathfinding&>(std::as_const(*this).navigation_for(entity));
}

void Simulation::move_unit(EntityId entity, float x, float y) {
    move_unit_with_route(entity, x, y, x, y);
}

void Simulation::move_unit_with_route(EntityId entity, float x, float y, float route_x, float route_y) {
    orders_.queued_moves.erase(entity);
    assign_move_target(entity, x, y, route_x, route_y);
}

bool Simulation::queue_unit_move_with_route(EntityId entity, float x, float y, float route_x, float route_y) {
    if (orders_.move_targets.find(entity) == orders_.move_targets.end()) {
        orders_.queued_moves.erase(entity);
        return assign_move_target(entity, x, y, route_x, route_y);
    }
    const auto& navigation = navigation_for(entity);
    const auto* position = component_manager_.get_component<Position>(entity);
    auto& queue = orders_.queued_moves[entity];
    if (!position || !std::isfinite(x) || !std::isfinite(y) ||
        !std::isfinite(route_x) || !std::isfinite(route_y) ||
        queue.size() + 1 >= MAX_MOVE_WAYPOINTS ||
        !navigation.is_walkable(navigation.to_grid_x(x), navigation.to_grid_y(y)) ||
        !navigation.is_walkable(navigation.to_grid_x(route_x), navigation.to_grid_y(route_y))) {
        if (queue.empty()) orders_.queued_moves.erase(entity);
        return false;
    }
    queue.push_back({{x, y, position->z}, {route_x, route_y, position->z}});
    return true;
}

std::vector<std::pair<float, float>> Simulation::get_unit_waypoints(EntityId entity) const {
    std::vector<std::pair<float, float>> waypoints;
    const auto target = orders_.move_targets.find(entity);
    if (target == orders_.move_targets.end()) return waypoints;
    waypoints.emplace_back(target->second.arrival.x, target->second.arrival.y);
    if (const auto queue = orders_.queued_moves.find(entity); queue != orders_.queued_moves.end()) {
        for (const auto& waypoint : queue->second) waypoints.emplace_back(waypoint.arrival.x, waypoint.arrival.y);
    }
    return waypoints;
}

std::size_t Simulation::queued_waypoint_count(EntityId entity) const {
    const auto queue = orders_.queued_moves.find(entity);
    return queue == orders_.queued_moves.end() ? 0 : queue->second.size();
}

bool Simulation::assign_move_target(EntityId entity, float x, float y, float route_x, float route_y) {
    auto& navigation = navigation_for(entity);
    auto* position = component_manager_.get_component<Position>(entity);
    auto* velocity = component_manager_.get_component<Velocity>(entity);
    if (!position || !velocity || !std::isfinite(x) || !std::isfinite(y) ||
        !std::isfinite(route_x) || !std::isfinite(route_y) ||
        !navigation.is_walkable(navigation.to_grid_x(x), navigation.to_grid_y(y)) ||
        !navigation.is_walkable(navigation.to_grid_x(route_x), navigation.to_grid_y(route_y))) {
        return false;
    }

    abandon_vtol_return(entity);
    if(auto* aircraft=component_manager_.get_component<Aircraft>(entity);
       aircraft && aircraft->status==Aircraft::Status::ON_GROUND) {
        if(aircraft->type==Aircraft::Type::VTOL) logistics_manager_.launch_vtol(entity);
        else logistics_manager_.queue_aircraft_for_takeoff(entity,
            logistics_manager_.find_nearest_aircraft_recovery_facility(aircraft->x,aircraft->y,entity));
    }
    if (auto* aircraft = component_manager_.get_component<Aircraft>(entity);
        aircraft && aircraft->status == Aircraft::Status::ON_GROUND && aircraft->type == Aircraft::Type::CONVENTIONAL) {
        // Parked on a strategic airfield: take off straight away.
        const auto* owner = component_manager_.get_component<Faction>(entity);
        float ax = 0.0f, ay = 0.0f;
        if (owner && nearest_friendly_airfield(owner->faction_id, position->x, position->y, ax, ay) &&
            motion::within(to_fixed(ax) - to_fixed(position->x), to_fixed(ay) - to_fixed(position->y), Fixed::from_int(300)) &&
            aircraft->fuel > 0.0f) {
            aircraft->status = Aircraft::Status::AIRBORNE;
            aircraft->mission = Aircraft::Mission::PATROL;
        }
    }
    if (const auto ferry = orders_.ferry_flights.find(entity); ferry != orders_.ferry_flights.end() && ferry->second.landed)
        orders_.ferry_flights.erase(ferry);
    orders_.air_orbits.erase(entity);
    orders_.move_targets[entity] = {
        {x, y, position->z},
        {route_x, route_y, position->z}
    };
    // Any ordinary order ends a yield; the yield itself sets the flag after.
    if (auto* steering = component_manager_.get_component<GroundSteering>(entity)) steering->yielding = false;
    return true;
}

void Simulation::move_units_formation(
    const std::vector<EntityId>& entities,
    Coord center_x,
    Coord center_y,
    Coord spacing,
    bool queued) {
    if (entities.empty() || !is_finite(center_x) || !is_finite(center_y) ||
        !is_finite(spacing) || spacing < movement::kMinimumFormationSpacingMeters) {
        return;
    }

    // The smallest square that holds everyone: the whole square root, rounded up.
    const int count = static_cast<int>(entities.size());
    int columns = static_cast<int>(mow::sim::isqrt_u64(static_cast<uint64_t>(count)));
    if (columns * columns < count) ++columns;
    const int rows = (count + columns - 1) / columns;
    Fixed effective_spacing = to_fixed(spacing);
    // Slots closer than a hull length would only be fought over by unit
    // separation, so ground formation slots leave a gap between hulls.
    if (entities.size() > 1) {
        for (const auto entity : entities) {
            if (const auto* steering = component_manager_.get_component<GroundSteering>(entity)) {
                effective_spacing = mow::sim::max(effective_spacing,
                    Fixed::from_int(2) * to_fixed(steering->footprint_radius) * to_fixed(movement::kFormationHullSpacing));
            }
        }
    }
    const Fixed min_x = to_fixed(pathfinding_.min_world_x_center()), max_x = to_fixed(pathfinding_.max_world_x_center());
    const Fixed min_y = to_fixed(pathfinding_.min_world_y_center()), max_y = to_fixed(pathfinding_.max_world_y_center());
    if (columns > 1) effective_spacing = mow::sim::min(effective_spacing, (max_x - min_x) / Fixed::from_int(columns - 1));
    if (rows > 1) effective_spacing = mow::sim::min(effective_spacing, (max_y - min_y) / Fixed::from_int(rows - 1));

    const Fixed half_width = Fixed::from_int(columns - 1) * effective_spacing / Fixed::from_int(2);
    const Fixed half_height = Fixed::from_int(rows - 1) * effective_spacing / Fixed::from_int(2);
    const Fixed route_x = mow::sim::clamp(to_fixed(center_x), min_x + half_width, max_x - half_width);
    const Fixed route_y = mow::sim::clamp(to_fixed(center_y), min_y + half_height, max_y - half_height);

    for (std::size_t index = 0; index < entities.size(); ++index) {
        const int row = static_cast<int>(index) / columns;
        const int column = static_cast<int>(index) % columns;
        const Coord arrival_x = to_coord(route_x + Fixed::from_int(column) * effective_spacing - half_width);
        const Coord arrival_y = to_coord(route_y + Fixed::from_int(row) * effective_spacing - half_height);
        if (queued) queue_unit_move_with_route(entities[index], arrival_x, arrival_y, to_coord(route_x), to_coord(route_y));
        else move_unit_with_route(entities[index], arrival_x, arrival_y, to_coord(route_x), to_coord(route_y));
    }
}

void Simulation::stop_unit(EntityId entity) {
    abandon_vtol_return(entity);
    orders_.patrol_orders.erase(entity);
    orders_.queued_moves.erase(entity);
    combat_manager_.unregister_entity(entity);
    auto* vel = component_manager_.get_component<Velocity>(entity);
    if (vel) {
        vel->x = 0.0f;
        vel->y = 0.0f;
        vel->z = 0.0f;
    }
    orders_.move_targets.erase(entity);
}

void Simulation::attack_unit(EntityId entity, EntityId target_id) {
    abandon_vtol_return(entity);
    combat_manager_.start_attack(entity, target_id, component_manager_);
}

void Simulation::patrol_unit(EntityId entity, float x, float y) {
    auto* position = component_manager_.get_component<Position>(entity);
    if (!position) return;
    stop_unit(entity);
    orders_.patrol_orders[entity] = {*position, {x, y, position->z}, false};
    move_unit(entity, x, y);
}

bool Simulation::vtol_recovery_point(EntityId entity, VtolRecoveryPoint& point) {
    const auto* aircraft = component_manager_.get_component<Aircraft>(entity);
    const auto* owner = component_manager_.get_component<Faction>(entity);
    if (!aircraft || !owner) return false;

    bool found = false;
    Coord airfield_x = 0, airfield_y = 0;
    if (nearest_friendly_airfield(owner->faction_id, aircraft->x, aircraft->y, airfield_x, airfield_y)) {
        point = {airfield_x, airfield_y, INVALID_ENTITY};
        found = true;
    }
    const EntityId facility_id =
        logistics_manager_.find_nearest_aircraft_recovery_facility(aircraft->x, aircraft->y, entity);
    if (const auto* facility = component_manager_.get_component<RecoveryFacility>(facility_id)) {
        // A tie goes to the recovery facility.
        if (!found || !motion::squared_less(
                to_fixed(point.x) - to_fixed(aircraft->x), to_fixed(point.y) - to_fixed(aircraft->y),
                to_fixed(facility->x) - to_fixed(aircraft->x), to_fixed(facility->y) - to_fixed(aircraft->y))) {
            point = {facility->x, facility->y, facility_id};
        }
        found = true;
    }
    if (found) return true;

    // No airfield anywhere: it sets down beside its command post, clear of the building.
    constexpr Fixed kCommandPostPadOffset = Fixed::from_int(15);
    const EntityId post = production_manager_.faction_line(owner->faction_id);
    const auto* position = component_manager_.get_component<Position>(post);
    if (!position || get_unit_is_dead(post)) return false;
    point = {to_coord(to_fixed(position->x) + kCommandPostPadOffset), position->y, INVALID_ENTITY};
    return true;
}

// One tick of a VTOL's flight home.
void Simulation::fly_vtol_home(EntityId entity, const VtolRecoveryPoint& point) {
    auto* aircraft = component_manager_.get_component<Aircraft>(entity);
    auto* position = component_manager_.get_component<Position>(entity);
    if (!aircraft || !position) return;
    aircraft->target_base = point.facility;

    const Fixed dx = to_fixed(point.x) - to_fixed(aircraft->x);
    const Fixed dy = to_fixed(point.y) - to_fixed(aircraft->y);
    const Fixed distance = motion::length(dx, dy);
    const Fixed speed = to_fixed(aircraft->cruise_speed);
    const Fixed step = motion::per_tick(speed);
    auto* velocity = component_manager_.get_component<Velocity>(entity);
    if (distance > step) {
        aircraft->x = to_coord(to_fixed(aircraft->x) + dx * step / distance);
        aircraft->y = to_coord(to_fixed(aircraft->y) + dy * step / distance);
        // The velocity gives the aircraft its heading, and lets fire control lead it.
        if (velocity) {
            velocity->x = to_coord(dx * speed / distance);
            velocity->y = to_coord(dy * speed / distance);
            velocity->z = 0;
        }
        return;
    }

    // Vertical touchdown, with no runway or queue. An airbase or carrier then services it from
    // its stores over time; at a map airfield or the command post it is ready at once, free.
    if (!logistics_manager_.land_vtol(entity, point.facility)) return;
    aircraft->x = point.x;
    aircraft->y = point.y;
    aircraft->airborne_time_ms = 0;
    if (aircraft->status == Aircraft::Status::ON_GROUND) {
        aircraft->fuel = aircraft->max_fuel;
        aircraft->material = aircraft->max_material;
        aircraft->ammunition = aircraft->max_ammunition;
    }
    position->z = terrain_.height_at(point.x, point.y);
    if (velocity) velocity->x = velocity->y = velocity->z = 0;
}

void Simulation::abandon_vtol_return(EntityId entity) {
    auto* aircraft = component_manager_.get_component<Aircraft>(entity);
    if (!aircraft || aircraft->type != Aircraft::Type::VTOL ||
        aircraft->status != Aircraft::Status::RETURNING) return;
    aircraft->status = Aircraft::Status::AIRBORNE;
    aircraft->mission = Aircraft::Mission::PATROL;
    aircraft->target_base = INVALID_ENTITY;
    if (auto* velocity = component_manager_.get_component<Velocity>(entity))
        velocity->x = velocity->y = velocity->z = 0;
}

void Simulation::return_unit(EntityId entity) {
    // A VTOL is dealt with first: with an airfield to go to it needs no command post.
    if (auto* aircraft = component_manager_.get_component<Aircraft>(entity);
        aircraft && aircraft->type == Aircraft::Type::VTOL) {
        VtolRecoveryPoint point;
        if (aircraft->status != Aircraft::Status::AIRBORNE || !vtol_recovery_point(entity, point)) return;
        stop_unit(entity);
        orders_.air_orbits.erase(entity);
        aircraft->status = Aircraft::Status::RETURNING;
        aircraft->mission = Aircraft::Mission::REFUEL;
        aircraft->target_base = point.facility;
        return;
    }

    const auto* owner = component_manager_.get_component<Faction>(entity);
    if (!owner) return;
    const auto base = production_manager_.faction_line(owner->faction_id);
    if (base == INVALID_ENTITY) return;
    
    const auto* base_pos = component_manager_.get_component<Position>(base);
    if (!base_pos) return;
    
    if (auto* vessel = component_manager_.get_component<NavalVessel>(entity)) {
        const EntityId naval_base = logistics_manager_.find_nearest_recovery_facility(
            vessel->x, vessel->y, RecoveryFacility::Type::NAVAL_BASE, entity
        );
        const auto* facility = component_manager_.get_component<RecoveryFacility>(naval_base);
        if (!facility) return;
        if (!motion::within(to_fixed(vessel->x) - to_fixed(facility->x), to_fixed(vessel->y) - to_fixed(facility->y),
                            to_fixed(facility->max_recovery_distance))) return;
        auto funds = production_manager_.storages().find(base);
        const float needed = std::max(0.0f, vessel->max_fuel - vessel->fuel);
        const float material_cost = needed * 0.1f;
        if (funds != production_manager_.storages().end() && funds->second.energy_storage >= needed &&
            funds->second.metal_storage >= material_cost) {
            funds->second.energy_storage -= needed;
            funds->second.metal_storage -= material_cost;
            // TEMPORARY Phase-2 bridge: naval recovery still consumes its
            // legacy logistics budget, so preserve the canonical Materials
            // snapshot until the logistics fuel migration removes this path.
            funds->second.tactical.materials.current = funds->second.metal_storage;
            logistics_manager_.resupply_naval_vessel(entity, needed);
        }
        stop_unit(entity);
        return;
    }

    if (auto* aircraft = component_manager_.get_component<Aircraft>(entity)) {
        auto estimate = logistics_manager_.estimate_safe_return(entity, pathfinding_);
        if (estimate.facility_id != INVALID_ENTITY) {
            stop_unit(entity);
            logistics_manager_.order_aircraft_return(entity, estimate.facility_id);
        } else {
            begin_airfield_return(entity);
        }
        return;
    }
    
    constexpr Fixed return_radius = Fixed::from_int(80);
    if (motion::within(to_fixed(get_unit_x(entity)) - to_fixed(base_pos->x),
                       to_fixed(get_unit_y(entity)) - to_fixed(base_pos->y), return_radius)) {
        stop_unit(entity);
    } else {
        move_unit(entity, base_pos->x, base_pos->y);
    }
}

void Simulation::build_structure(EntityId entity, float x, float y, UnitType unit_type) {
    auto* faction = component_manager_.get_component<Faction>(entity);
    if (faction) order_unit(faction->faction_id, unit_type, x, y);
}

bool Simulation::order_unit(FactionId faction, UnitType type, float x, float y) {
    if (needs_delivery(type)) return order_delivery(faction, type);
    const EntityId line = production_manager_.faction_line(faction);
    return line != INVALID_ENTITY && production_manager_.queue_unit(line, faction, type, x, y);
}

bool Simulation::needs_delivery(UnitType type) const {
    if (!forces_by_transport_) return false;
    const auto proto = get_unit_prototypes().find(type);
    return proto != get_unit_prototypes().end() && !proto->second.is_aircraft && !proto->second.is_naval;
}

int Simulation::inbound_count(FactionId faction) const {
    int count = 0;
    for (const auto& force : inbound_forces_) count += force.faction == faction ? 1 : 0;
    return count;
}

int Simulation::inbound_unit_count(FactionId faction) const {
    int count = 0;
    for (const auto& force : inbound_forces_) count += force.faction == faction ? force.count : 0;
    return count;
}

bool Simulation::set_landing_zone(FactionId faction, float x, float y) {
    const auto index = static_cast<size_t>(faction);
    if (index >= FACTION_COUNT || !std::isfinite(x) || !std::isfinite(y) ||
        !pathfinding_.is_walkable(pathfinding_.to_grid_x(x), pathfinding_.to_grid_y(y)) || !is_land_position(x, y)) {
        return false;
    }
    has_landing_zone_[index] = true;
    landing_zones_[index] = {x, y};
    return true;
}

bool Simulation::landing_site(FactionId faction, float& x, float& y) const {
    float airfield_x = 0.0f;
    float airfield_y = 0.0f;
    if (territorial_control_.get_active_installation_position(faction, InstallationType::AIRFIELD, airfield_x, airfield_y)) {
        // Land just clear of the airfield's runway: beyond either end of its
        // 750 m site first, then beside it, taking the nearest ground that a
        // unit can actually stand on.
        const float distances[] = {460.0f, 520.0f, 600.0f, 700.0f, 850.0f, 1000.0f};
        for (const float distance : distances) {
            for (const float direction : {1.0f, -1.0f}) {
                const float site_y = airfield_y + direction * distance;
                if (pathfinding_.is_walkable(pathfinding_.to_grid_x(airfield_x), pathfinding_.to_grid_y(site_y)) &&
                    is_land_position(airfield_x, site_y)) {
                    x = airfield_x;
                    y = site_y;
                    return true;
                }
            }
        }
        for (const float distance : {210.0f, 300.0f, 420.0f}) {
            for (const float direction : {1.0f, -1.0f}) {
                const float site_x = airfield_x + direction * distance;
                if (pathfinding_.is_walkable(pathfinding_.to_grid_x(site_x), pathfinding_.to_grid_y(airfield_y)) &&
                    is_land_position(site_x, airfield_y)) {
                    x = site_x;
                    y = airfield_y;
                    return true;
                }
            }
        }
        // An airfield with no open ground around it cannot receive forces.
        return false;
    }
    const auto index = static_cast<size_t>(faction);
    if (index < FACTION_COUNT && has_landing_zone_[index]) {
        x = landing_zones_[index][0];
        y = landing_zones_[index][1];
        return true;
    }
    return false;
}

std::string Simulation::delivery_refusal(FactionId faction, UnitType type) const {
    const auto proto = get_unit_prototypes().find(type);
    if (proto == get_unit_prototypes().end() || proto->second.faction != faction) return "UNKNOWN UNIT";
    float x = 0.0f;
    float y = 0.0f;
    if (!landing_site(faction, x, y)) return "AIRFIELD REQUIRED FOR REINFORCEMENTS";
    if (inbound_count(faction) >= kMaxInboundForces) return "TRANSPORT QUEUE FULL";
    if (unit_count(faction) + inbound_unit_count(faction) >= unit_cap_per_player_) return "UNIT CAP REACHED";
    const EntityId line = production_manager_.faction_line(faction);
    const auto line_it = production_manager_.production_lines().find(line);
    if (line_it == production_manager_.production_lines().end()) return "NO PRODUCTION LINE";
    const auto storage = production_manager_.storages().find(line_it->second.storage_id);
    const float cost = production_manager_.get_unit_metal_cost(faction, type);
    if (storage == production_manager_.storages().end() || storage->second.tactical.materials.current < cost) {
        return "INSUFFICIENT MATERIALS";
    }
    return {};
}

bool Simulation::order_delivery(FactionId faction, UnitType type) {
    if (!delivery_refusal(faction, type).empty()) return false;
    const auto& proto = get_unit_prototypes().at(type);
    const float cost = production_manager_.get_unit_metal_cost(faction, type);
    if (!production_manager_.deduct_faction_resources(faction, cost, 0.0f)) return false;
    const float seconds = proto.build_time_seconds + kTransitSeconds;
    inbound_forces_.push_back({faction, type, tick_ + static_cast<uint32_t>(std::ceil(seconds * 20.0f))});
    return true;
}

bool Simulation::configure_transport_route(FactionId faction, GroundTransport mode,
                                            float entry_x, float entry_y, float terminal_x, float terminal_y) {
    const size_t side = static_cast<size_t>(faction);
    const int route = static_cast<int>(mode) - 1;
    if (side >= FACTION_COUNT || route < 0 || route >= 2 ||
        !std::isfinite(entry_x) || !std::isfinite(entry_y) ||
        !std::isfinite(terminal_x) || !std::isfinite(terminal_y)) return false;
    const auto length = motion::distance_between(entry_x, entry_y, terminal_x, terminal_y);
    if (length < 100.0f || length > 20000.0f) return false;
    for (int sample = 0, count = std::max(1, static_cast<int>(std::ceil(length / 100.0f))); sample <= count; ++sample) {
        const float fraction = static_cast<float>(sample) / static_cast<float>(count);
        if (!is_land_position(entry_x + (terminal_x - entry_x) * fraction,
                              entry_y + (terminal_y - entry_y) * fraction)) return false;
    }
    transport_routes_[side][static_cast<size_t>(route)] = {true, entry_x, entry_y, terminal_x, terminal_y};
    if (mode == GroundTransport::ROAD) {
        RoadSegment paved;
        paved.owner = faction;
        paved.start_x = to_fixed(entry_x);
        paved.start_y = to_fixed(entry_y);
        paved.end_x = to_fixed(terminal_x);
        paved.end_y = to_fixed(terminal_y);
        paved.width = Fixed::from_int(12);
        paved.completed = true;
        apply_completed_road(paved);
    }
    return true;
}

Simulation::TransportRoute Simulation::transport_route(FactionId faction, GroundTransport mode) const {
    const size_t side = static_cast<size_t>(faction);
    const int route = static_cast<int>(mode) - 1;
    if (side >= FACTION_COUNT || route < 0 || route >= 2) return {};
    return transport_routes_[side][static_cast<size_t>(route)];
}

std::string Simulation::delivery_refusal_via(FactionId faction, UnitType type, GroundTransport mode) const {
    if (mode == GroundTransport::AIR) return delivery_refusal(faction, type);
    if (mode == GroundTransport::SEA) return sea_delivery_refusal(faction, type, 0);
    const auto proto = get_unit_prototypes().find(type);
    if (!forces_by_transport_ || proto == get_unit_prototypes().end() || proto->second.faction != faction ||
        !needs_delivery(type)) return "UNKNOWN GROUND FORCE";
    if (!transport_route(faction, mode).enabled) return mode == GroundTransport::RAIL ? "RAIL ROUTE UNAVAILABLE" : "ROAD ROUTE UNAVAILABLE";
    if (inbound_count(faction) >= kMaxInboundForces) return "TRANSPORT QUEUE FULL";
    if (unit_count(faction) + inbound_unit_count(faction) >= unit_cap_per_player_) return "UNIT CAP REACHED";
    const EntityId line = production_manager_.faction_line(faction);
    const auto line_it = production_manager_.production_lines().find(line);
    if (line_it == production_manager_.production_lines().end()) return "NO PRODUCTION LINE";
    const auto storage = production_manager_.storages().find(line_it->second.storage_id);
    const float cost = production_manager_.get_unit_metal_cost(faction, type);
    if (storage == production_manager_.storages().end() || storage->second.tactical.materials.current < cost)
        return "INSUFFICIENT MATERIALS";
    return {};
}

bool Simulation::order_delivery_via(FactionId faction, UnitType type, GroundTransport mode) {
    if (mode == GroundTransport::AIR) return order_delivery(faction, type);
    if (mode == GroundTransport::SEA) return order_sea_delivery(faction, type, 0);
    if (!delivery_refusal_via(faction, type, mode).empty()) return false;
    const float cost = production_manager_.get_unit_metal_cost(faction, type);
    if (!production_manager_.deduct_faction_resources(faction, cost, 0.0f)) return false;
    const auto route = transport_route(faction, mode);
    const auto length = motion::distance_between(route.entry_x, route.entry_y, route.terminal_x, route.terminal_y);
    const float speed = mode == GroundTransport::RAIL ? 45.0f : 25.0f;
    int queued_on_route = 0;
    for (const auto& inbound : inbound_forces_)
        if (inbound.faction == faction && inbound.route_mode == static_cast<uint8_t>(mode)) ++queued_on_route;
    const float departure_seconds = get_unit_prototypes().at(type).build_time_seconds + queued_on_route * 8.0f;
    const float seconds = departure_seconds + length / speed;
    InboundForce force{faction, type, tick_ + static_cast<uint32_t>(std::ceil(seconds * 20.0f))};
    force.route_mode = static_cast<uint8_t>(mode);
    force.order_id = next_transport_order_id_++;
    force.launch_tick = tick_ + static_cast<uint32_t>(std::ceil(departure_seconds * 20.0f));
    inbound_forces_.push_back(force);
    return true;
}

size_t Simulation::issue_ground_transport_command(FactionId faction, UnitType type, GroundTransport mode) {
    if (mode != GroundTransport::ROAD && mode != GroundTransport::RAIL) return 0;
    if (!delivery_refusal_via(faction, type, mode).empty()) return 0;
    const EntityId post = production_manager_.faction_line(faction);
    if (post == INVALID_ENTITY) return 0;
    const uint32_t flag = mode == GroundTransport::ROAD ? ROAD_DELIVERY_ORDER_FLAG : RAIL_DELIVERY_ORDER_FLAG;
    return issue_commands({post}, faction, CommandType::BUILD, 0.0f, 0.0f, flag | static_cast<uint32_t>(type));
}

bool Simulation::add_port(uint32_t id, float x, float y, float berth_x, float berth_y, float entry_x, float entry_y, int owner) {
    Port port;
    port.id = id;
    port.x = x;
    port.y = y;
    port.berth_x = berth_x;
    port.berth_y = berth_y;
    port.entry_x = entry_x;
    port.entry_y = entry_y;
    port.owner = owner;
    return port_network_.add(port);
}

std::optional<UnitType> Simulation::cargo_ship_type(FactionId faction) const {
    std::optional<UnitType> cargo;
    for (const auto& [type, prototype] : get_unit_prototypes()) {
        if (prototype.faction == faction && prototype.cargo_transport && prototype.is_naval && (!cargo || type < *cargo)) cargo = type;
    }
    return cargo;
}

bool Simulation::sea_lane_contested(FactionId faction, uint32_t port_id) const {
    const Port* port = port_network_.port(port_id);
    if (!port) return true;
    const float lane_x = port->berth_x - port->entry_x;
    const float lane_y = port->berth_y - port->entry_y;
    const float lane_length_squared = std::max(lane_x * lane_x + lane_y * lane_y, 1.0f);
    // Only what the side can see blocks it, so a lane never gives away a hidden ship.
    for (const EntityId enemy : seen_enemies(faction)) {
        const auto* position = component_manager_.get_component<Position>(enemy);
        const auto* data = component_manager_.get_component<UnitData>(enemy);
        const auto* weapon = component_manager_.get_component<Weapon>(enemy);
        if (!position || !data || !weapon || weapon->damage <= 0.0f) continue;
        const auto prototype = get_unit_prototypes().find(static_cast<UnitType>(data->unit_type));
        if (prototype == get_unit_prototypes().end() || !prototype->second.is_naval) continue;
        const float along = std::clamp(((position->x - port->entry_x) * lane_x + (position->y - port->entry_y) * lane_y) / lane_length_squared, 0.0f, 1.0f);
        const float nearest_x = port->entry_x + lane_x * along;
        const float nearest_y = port->entry_y + lane_y * along;
        if (motion::in_reach(position->x, position->y, nearest_x, nearest_y, kSeaLaneClearance)) return true;
    }
    return false;
}

EntityId Simulation::port_attack_target(FactionId faction, float x, float y, float radius) const {
    EntityId best = INVALID_ENTITY;
    float best_distance = radius;
    for (const auto& [id, port] : port_network_.ports()) {
        if (port.owner < 0 || port.owner == static_cast<int>(faction) || port.destroyed || port.entity == INVALID_ENTITY) continue;
        if (!is_visible_to(faction, port.entity)) continue;
        const auto distance = motion::distance_between(x, y, port.x, port.y);
        if (distance <= best_distance) {
            best_distance = distance;
            best = port.entity;
        }
    }
    return best;
}

uint32_t Simulation::choose_port(FactionId faction) const {
    const EntityId line = production_manager_.faction_line(faction);
    const auto storage = production_manager_.storages().find(line);
    uint32_t best = 0;
    float best_distance = std::numeric_limits<float>::infinity();
    for (const uint32_t id : port_network_.usable_by(static_cast<int>(faction))) {
        if (sea_lane_contested(faction, id)) continue;
        const Port& port = *port_network_.port(id);
        const float distance = storage == production_manager_.storages().end() ? 0.0f
            : motion::distance_between(storage->second.x, storage->second.y, port.x, port.y);
        if (distance < best_distance) {
            best_distance = distance;
            best = id;
        }
    }
    return best;
}

std::string Simulation::sea_delivery_refusal(FactionId faction, UnitType type, uint32_t port_id) const {
    const auto proto = get_unit_prototypes().find(type);
    if (!forces_by_transport_ || proto == get_unit_prototypes().end() || proto->second.faction != faction ||
        !needs_delivery(type)) return "UNKNOWN GROUND FORCE";
    if (!cargo_ship_type(faction)) return "NO CARGO SHIP";
    if (port_network_.owned_by(static_cast<int>(faction)).empty()) return "NO PORT HELD";
    if (port_network_.usable_by(static_cast<int>(faction)).empty()) return "PORT DESTROYED";
    if (port_id != 0) {
        const Port* port = port_network_.port(port_id);
        if (!port || port->owner != static_cast<int>(faction)) return "PORT NOT HELD";
        if (port->destroyed) return "PORT DESTROYED";
        if (sea_lane_contested(faction, port_id)) return "SEA LANE CONTESTED";
    } else if (choose_port(faction) == 0) {
        return "SEA LANE CONTESTED";
    }
    if (inbound_count(faction) >= kMaxInboundForces) return "TRANSPORT QUEUE FULL";
    if (unit_count(faction) + inbound_unit_count(faction) >= unit_cap_per_player_) return "UNIT CAP REACHED";
    const EntityId line = production_manager_.faction_line(faction);
    const auto line_it = production_manager_.production_lines().find(line);
    if (line_it == production_manager_.production_lines().end()) return "NO PRODUCTION LINE";
    const auto storage = production_manager_.storages().find(line_it->second.storage_id);
    const float cost = production_manager_.get_unit_metal_cost(faction, type);
    if (storage == production_manager_.storages().end() || storage->second.tactical.materials.current < cost)
        return "INSUFFICIENT MATERIALS";
    return {};
}

bool Simulation::order_sea_delivery(FactionId faction, UnitType type, uint32_t port_id) {
    if (!sea_delivery_refusal(faction, type, port_id).empty()) return false;
    if (port_id == 0) port_id = choose_port(faction);
    const Port* port = port_network_.port(port_id);
    if (!port) return false;
    const float cost = production_manager_.get_unit_metal_cost(faction, type);
    if (!production_manager_.deduct_faction_resources(faction, cost, 0.0f)) return false;
    const auto ship = cargo_ship_type(faction);
    const float speed = ship ? std::max(get_unit_prototypes().at(*ship).speed, 1.0f) : 7.0f;
    const auto sailing = motion::distance_between(port->entry_x, port->entry_y, port->berth_x, port->berth_y) / speed;
    int queued_by_sea = 0;
    for (const auto& inbound : inbound_forces_)
        if (inbound.faction == faction && inbound.route_mode == static_cast<uint8_t>(GroundTransport::SEA)) ++queued_by_sea;
    // Orders fill a ship four at a time; each further ship leaves a little later.
    const float departure_seconds = get_unit_prototypes().at(type).build_time_seconds + (queued_by_sea / kShipCapacity) * 8.0f;
    InboundForce force{faction, type, tick_ + static_cast<uint32_t>(std::ceil((departure_seconds + sailing) * 20.0f))};
    force.route_mode = static_cast<uint8_t>(GroundTransport::SEA);
    force.port_id = port_id;
    force.order_id = next_transport_order_id_++;
    force.launch_tick = tick_ + static_cast<uint32_t>(std::ceil(departure_seconds * 20.0f));
    inbound_forces_.push_back(force);
    return true;
}

bool Simulation::is_warship(UnitType type) const {
    const auto proto = get_unit_prototypes().find(type);
    return proto != get_unit_prototypes().end() && proto->second.is_naval && !proto->second.cargo_transport;
}

std::string Simulation::naval_order_refusal(FactionId faction, UnitType type) const {
    const auto proto = get_unit_prototypes().find(type);
    if (!forces_by_transport_ || proto == get_unit_prototypes().end() || proto->second.faction != faction || !is_warship(type))
        return "UNKNOWN WARSHIP";
    if (port_network_.owned_by(static_cast<int>(faction)).empty()) return "NO PORT HELD";
    if (port_network_.usable_by(static_cast<int>(faction)).empty()) return "PORT DESTROYED";
    if (inbound_count(faction) >= kMaxInboundForces) return "TRANSPORT QUEUE FULL";
    if (unit_count(faction) + inbound_unit_count(faction) >= unit_cap_per_player_) return "UNIT CAP REACHED";
    const EntityId line = production_manager_.faction_line(faction);
    const auto line_it = production_manager_.production_lines().find(line);
    if (line_it == production_manager_.production_lines().end()) return "NO PRODUCTION LINE";
    const auto storage = production_manager_.storages().find(line_it->second.storage_id);
    const float cost = production_manager_.get_unit_metal_cost(faction, type);
    if (storage == production_manager_.storages().end() || storage->second.tactical.materials.current < cost)
        return "INSUFFICIENT MATERIALS";
    return {};
}

bool Simulation::order_naval_unit(FactionId faction, UnitType type) {
    if (!naval_order_refusal(faction, type).empty()) return false;
    // Built at the held port nearest the command post, contested or not.
    const EntityId line = production_manager_.faction_line(faction);
    const auto storage = production_manager_.storages().find(line);
    uint32_t port_id = 0;
    float best = std::numeric_limits<float>::infinity();
    for (const uint32_t id : port_network_.usable_by(static_cast<int>(faction))) {
        const Port& port = *port_network_.port(id);
        const float distance = storage == production_manager_.storages().end() ? 0.0f
            : motion::distance_between(storage->second.x, storage->second.y, port.x, port.y);
        if (distance < best) {
            best = distance;
            port_id = id;
        }
    }
    if (port_id == 0) return false;
    const float cost = production_manager_.get_unit_metal_cost(faction, type);
    if (!production_manager_.deduct_faction_resources(faction, cost, 0.0f)) return false;
    const float seconds = get_unit_prototypes().at(type).build_time_seconds;
    InboundForce force{faction, type, tick_ + static_cast<uint32_t>(std::ceil(seconds * 20.0f))};
    force.route_mode = static_cast<uint8_t>(GroundTransport::SEA);
    force.port_id = port_id;
    force.naval_build = true;
    force.order_id = next_transport_order_id_++;
    force.launch_tick = force.arrive_tick;
    inbound_forces_.push_back(force);
    return true;
}

size_t Simulation::issue_naval_command(FactionId faction, UnitType type) {
    if (!naval_order_refusal(faction, type).empty()) return 0;
    const EntityId post = production_manager_.faction_line(faction);
    if (post == INVALID_ENTITY) return 0;
    return issue_commands({post}, faction, CommandType::BUILD, 0.0f, 0.0f, NAVAL_ORDER_FLAG | static_cast<uint32_t>(type));
}

size_t Simulation::issue_sea_delivery_command(FactionId faction, UnitType type, uint32_t port_id) {
    if (port_id > 255 || !sea_delivery_refusal(faction, type, port_id).empty()) return 0;
    const EntityId post = production_manager_.faction_line(faction);
    if (post == INVALID_ENTITY) return 0;
    return issue_commands({post}, faction, CommandType::BUILD, 0.0f, 0.0f,
        SEA_DELIVERY_ORDER_FLAG | (port_id << 8) | static_cast<uint32_t>(type));
}

EntityId Simulation::launch_cargo_ship(FactionId faction, const Port& port) {
    const auto ship_type = cargo_ship_type(faction);
    if (!ship_type) return INVALID_ENTITY;
    const int spawned = create_unit_with_type(port.entry_x, port.entry_y, *ship_type, faction);
    if (spawned < 0) return INVALID_ENTITY;
    const auto ship = static_cast<EntityId>(spawned);
    move_unit(ship, port.berth_x, port.berth_y);
    return ship;
}

// The cargo comes ashore on open ground beside the quay, on its own spot.
bool Simulation::unload_at_port(const InboundForce& force, const Port& port) {
    constexpr float kGoldenAngle = 2.39996323f;
    for (int attempt = 0; attempt < 24; ++attempt) {
        const float turn = static_cast<float>(force.order_id + static_cast<uint32_t>(attempt) * 5u);
        const float radius = 25.0f + 8.0f * static_cast<float>(attempt);
        const motion::Angle bearing = to_angle(turn * kGoldenAngle);
        const Fixed reach = to_fixed(radius);
        const Coord x = to_coord(to_fixed(port.x) + mow::sim::cos(bearing) * reach);
        const Coord y = to_coord(to_fixed(port.y) + mow::sim::sin(bearing) * reach);
        if (!is_land_position(x, y)) continue;
        if (create_unit_with_type(x, y, force.type, force.faction) >= 0) return true;
    }
    return false;
}

std::vector<EntityId> Simulation::get_entity_list() const {
    auto entities = entity_manager_.get_entities();
    std::erase_if(entities, [this](EntityId entity) { return component_manager_.get_component<PortFacility>(entity) != nullptr; });
    return entities;
}

void Simulation::update_ports(float delta_ms) {
    if (!port_network_.active()) return;
    std::vector<PortPresence> presence;
    const auto entities = component_manager_.entities_with<Position, Faction, GroundSteering>(entity_manager_.get_entities());
    presence.reserve(entities.size());
    for (const auto entity : entities) {
        const auto* position = component_manager_.get_component<Position>(entity);
        const auto* faction = component_manager_.get_component<Faction>(entity);
        const auto* health = component_manager_.get_component<Health>(entity);
        if (position && faction && (!health || !health->is_dead)) {
            presence.push_back({static_cast<int>(faction->faction_id), position->x, position->y});
        }
    }
    port_network_.update(delta_ms, presence);
    repair_ports(delta_ms);
    sync_port_facilities();
}

// Engineers of the side that holds a port rebuild it, at a price in Materials.
// Rubble comes back into service once repair passes kPortServiceFraction.
void Simulation::repair_ports(float delta_ms) {
    const float seconds = delta_ms / 1000.0f;
    for (const auto& [id, held] : port_network_.ports()) {
        if (held.owner < 0 || held.hp >= kPortMaxHealth) continue;
        int engineers = 0;
        for (const auto unit : component_manager_.entities_with<Position, Faction, GroundSteering>(entity_manager_.get_entities())) {
            const auto* position = component_manager_.get_component<Position>(unit);
            const auto* faction = component_manager_.get_component<Faction>(unit);
            const auto* health = component_manager_.get_component<Health>(unit);
            if (!position || !faction || static_cast<int>(faction->faction_id) != held.owner || (health && health->is_dead) ||
                !is_construction_unit(unit)) continue;
            if (motion::in_reach(held.x, held.y, position->x, position->y, kPortCaptureRadius)) ++engineers;
        }
        if (engineers == 0) continue;
        Port* port = port_network_.mutable_port(id);
        const float repaired = std::min(kPortMaxHealth - port->hp, kPortRepairRate * static_cast<float>(engineers) * seconds);
        if (repaired <= 0.0f || !production_manager_.deduct_faction_resources(static_cast<FactionId>(port->owner), repaired * kPortRepairCostPerHealth, 0.0f)) continue;
        port->hp = std::min(kPortMaxHealth, port->hp + repaired);
        // A standing port's hit points live on its facility; repair mends that.
        if (port->entity != INVALID_ENTITY) {
            if (auto* facility = component_manager_.get_component<Health>(port->entity))
                facility->current = std::min(kPortMaxHealth, facility->current + repaired);
        }
        if (port->destroyed && port->hp >= kPortMaxHealth * kPortServiceFraction) port->destroyed = false;
    }
}

// A held, standing port has a facility entity with the port's hit points and
// its owner's faction, so enemy weapons see it and shoot it. Neutral and ruined
// ports have none. When the facility is shot to nothing the port becomes rubble.
void Simulation::sync_port_facilities() {
    for (const auto& [id, held] : port_network_.ports()) {
        Port* port = port_network_.mutable_port(id);
        const bool alive = port->entity != INVALID_ENTITY && entity_manager_.is_alive(port->entity);
        if (port->destroyed) {
            // Rubble has no facility, whatever its hit points were a moment ago.
            if (alive) destroy_unit(port->entity);
            port->entity = INVALID_ENTITY;
            continue;
        }
        if (alive) {
            const auto* health = component_manager_.get_component<Health>(port->entity);
            if (health) port->hp = std::clamp(health->current, 0.0f, kPortMaxHealth);
            if (!health || health->is_dead || health->current <= 0.0f) {
                port->hp = 0.0f;
                port->destroyed = true;
                destroy_unit(port->entity);
                port->entity = INVALID_ENTITY;
                continue;
            }
        } else if (port->entity != INVALID_ENTITY) {
            // The facility was removed elsewhere: it was destroyed.
            port->hp = 0.0f;
            port->destroyed = true;
            port->entity = INVALID_ENTITY;
        }
        const bool should_stand = port->owner >= 0 && !port->destroyed;
        if (!should_stand) {
            if (port->entity != INVALID_ENTITY) {
                destroy_unit(port->entity);
                port->entity = INVALID_ENTITY;
            }
            continue;
        }
        if (port->entity == INVALID_ENTITY) {
            const Entity facility = entity_manager_.create_entity();
            component_manager_.add_component(facility.id, Position{port->x, port->y, terrain_.height_at(port->x, port->y)});
            component_manager_.add_component(facility.id, Health{port->hp, kPortMaxHealth});
            component_manager_.add_component(facility.id, Faction{static_cast<FactionId>(port->owner)});
            component_manager_.add_component(facility.id, PortFacility{id});
            spatial_grid_.insert(facility.id, port->x, port->y);
            port->entity = facility.id;
        } else {
            // Capture changes the faction the facility belongs to.
            if (auto* faction = component_manager_.get_component<Faction>(port->entity)) {
                faction->faction_id = static_cast<FactionId>(port->owner);
            }
            if (auto* health = component_manager_.get_component<Health>(port->entity)) health->max = kPortMaxHealth;
        }
    }
}

std::string Simulation::paradrop_refusal(FactionId faction, UnitType type, float x, float y, int count) const {
    const auto proto = get_unit_prototypes().find(type);
    if (proto == get_unit_prototypes().end() || proto->second.faction != faction) return "UNKNOWN UNIT";
    if (!forces_by_transport_ || !needs_delivery(type) || !proto->second.airdrop) return "CANNOT BE AIRDROPPED";
    if (count < 1 || count > kMaxParadropStick) return "BAD STICK SIZE";
    if (!cargo_aircraft_type(faction)) return "NO CARGO AIRCRAFT";
    if (!std::isfinite(x) || !std::isfinite(y) || !is_land_position(x, y) ||
        !pathfinding_.is_walkable(pathfinding_.to_grid_x(x), pathfinding_.to_grid_y(y))) return "NO DROP ZONE THERE";
    // Nobody jumps blind: the drop zone must be watched when the drop is ordered.
    if (!can_see(faction, x, y)) return "DROP ZONE NOT SCOUTED";
    if (inbound_count(faction) >= kMaxInboundForces) return "TRANSPORT QUEUE FULL";
    if (unit_count(faction) + inbound_unit_count(faction) + count > unit_cap_per_player_) return "UNIT CAP REACHED";
    const EntityId line = production_manager_.faction_line(faction);
    const auto line_it = production_manager_.production_lines().find(line);
    if (line_it == production_manager_.production_lines().end()) return "NO PRODUCTION LINE";
    const auto storage = production_manager_.storages().find(line_it->second.storage_id);
    const float cost = production_manager_.get_unit_metal_cost(faction, type) * static_cast<float>(count);
    if (storage == production_manager_.storages().end() || storage->second.tactical.materials.current < cost) {
        return "INSUFFICIENT MATERIALS";
    }
    return {};
}

float Simulation::paradrop_seconds(UnitType type, float x) const {
    const auto proto = get_unit_prototypes().find(type);
    if (proto == get_unit_prototypes().end()) return 0.0f;
    const auto cargo = cargo_aircraft_type(proto->second.faction);
    const float speed = cargo ? get_unit_prototypes().at(*cargo).speed : 90.0f;
    const float entry_x = pathfinding_.min_world_x_center() - pathfinding_.cell_size();
    const float flight = std::max(0.0f, x - entry_x - kParadropReleaseRadius) / speed;
    return proto->second.build_time_seconds + flight + kParachuteSeconds;
}

std::optional<UnitType> Simulation::cargo_aircraft_type(FactionId faction) const {
    std::optional<UnitType> cargo;
    for (const auto& [type, prototype] : get_unit_prototypes()) {
        if (prototype.faction == faction && prototype.cargo_transport && prototype.is_aircraft && (!cargo || type < *cargo)) cargo = type;
    }
    return cargo;
}

EntityId Simulation::launch_cargo_aircraft(FactionId faction, float x, float y) {
    const auto cargo = cargo_aircraft_type(faction);
    if (!cargo) return INVALID_ENTITY;
    const float entry_x = pathfinding_.min_world_x_center() - pathfinding_.cell_size();
    const int spawned = create_unit_with_type(entry_x, y, *cargo, faction);
    if (spawned < 0) return INVALID_ENTITY;
    const auto transport = static_cast<EntityId>(spawned);
    if (auto* aircraft = component_manager_.get_component<Aircraft>(transport)) {
        aircraft->status = Aircraft::Status::AIRBORNE;
        aircraft->mission = Aircraft::Mission::RECON;
        aircraft->max_airborne_time_ms = 0.0f;
        aircraft->fuel_consumption_rate = 0.0f;
        aircraft->material_consumption_rate = 0.0f;
    }
    move_unit(transport, x, y);
    return transport;
}

bool Simulation::order_paradrop(FactionId faction, UnitType type, float x, float y, int count) {
    if (!paradrop_refusal(faction, type, x, y, count).empty()) return false;
    const float cost = production_manager_.get_unit_metal_cost(faction, type) * static_cast<float>(count);
    if (!production_manager_.deduct_faction_resources(faction, cost, 0.0f)) return false;
    InboundForce force{faction, type, tick_ + static_cast<uint32_t>(std::ceil(paradrop_seconds(type, x) * 20.0f))};
    force.airdrop = true;
    force.count = count;
    force.launch_tick = tick_ + static_cast<uint32_t>(std::ceil(get_unit_prototypes().at(type).build_time_seconds * 20.0f));
    force.drop_x = x;
    force.drop_y = y;
    force.drop_sequence = paradrop_sequence_++;
    inbound_forces_.push_back(force);
    return true;
}

size_t Simulation::issue_fuel_shipment_command(FactionId faction, bool by_sea) {
    const EntityId post = production_manager_.faction_line(faction);
    if (post == INVALID_ENTITY) return 0;
    return issue_commands({post}, faction, CommandType::BUILD, 0.0f, 0.0f,
        FUEL_SHIPMENT_ORDER_FLAG | (by_sea ? SEA_DELIVERY_ORDER_FLAG : 0u));
}

size_t Simulation::issue_paradrop_command(FactionId faction, UnitType type, float x, float y, int count) {
    const EntityId post = production_manager_.faction_line(faction);
    if (post == INVALID_ENTITY || count < 1 || count > kMaxParadropStick) return 0;
    return issue_commands({post}, faction, CommandType::BUILD, x, y,
        PARADROP_ORDER_FLAG | (static_cast<uint32_t>(count) << PARADROP_COUNT_SHIFT) | static_cast<uint32_t>(type));
}

void Simulation::deliver_inbound_forces() {
    if (inbound_forces_.empty()) return;
    std::array<int, FACTION_COUNT> landed{};
    for (size_t index = 0; index < inbound_forces_.size();) {
        const auto force = inbound_forces_[index];
        float site_x = 0.0f;
        float site_y = 0.0f;
        if (force.airdrop && !force.released) {
            auto& flight = inbound_forces_[index];
            if (flight.transport == INVALID_ENTITY) {
                // Ready: the aircraft takes off from beyond the west map edge.
                if (tick_ >= flight.launch_tick) flight.transport = launch_cargo_aircraft(flight.faction, flight.drop_x, flight.drop_y);
                ++index;
                continue;
            }
            const auto* position = component_manager_.get_component<Position>(flight.transport);
            if (!position || get_unit_is_dead(flight.transport)) {
                ++paradrops_lost_[static_cast<size_t>(flight.faction)];
                inbound_forces_.erase(inbound_forces_.begin() + static_cast<std::ptrdiff_t>(index));
                continue;
            }
            const auto distance = motion::distance_between(position->x, position->y, flight.drop_x, flight.drop_y);
            const auto* data = component_manager_.get_component<UnitData>(flight.transport);
            const float speed = std::max(data ? data->speed : 90.0f, 1.0f);
            if (distance <= kParadropReleaseRadius) {
                // Released over the zone: the unit comes down under canopy and
                // the aircraft, unloaded, leaves the theatre.
                flight.released = true;
                flight.arrive_tick = tick_ + static_cast<uint32_t>(std::ceil(kParachuteSeconds * 20.0f));
                destroy_unit(flight.transport);
                flight.transport = INVALID_ENTITY;
            } else {
                flight.arrive_tick = tick_ + static_cast<uint32_t>(std::ceil(
                    ((distance - kParadropReleaseRadius) / speed + kParachuteSeconds) * 20.0f));
            }
            ++index;
            continue;
        }
        if (force.airdrop) {
            if (force.arrive_tick > tick_) {
                ++index;
                continue;
            }
            // The stick jumps together. A unit the cap or the ground refuses
            // stays in the air with the rest until there is room.
            auto& drop = inbound_forces_[index];
            while (drop.count > 0 && unit_count(drop.faction) < unit_cap_per_player_ && land_paradrop(drop)) {
                ++drop.dropped;
                --drop.count;
            }
            if (drop.count <= 0) {
                inbound_forces_.erase(inbound_forces_.begin() + static_cast<std::ptrdiff_t>(index));
            } else {
                ++index;
            }
            continue;
        }
        if (force.naval_build) {
            // A warship is launched at its port's berth once it is built, on the
            // first free spot of water; it waits there if its port is lost.
            const Port* port = port_network_.port(force.port_id);
            if (force.arrive_tick > tick_ || !port || port->owner != static_cast<int>(force.faction) || port->destroyed ||
                unit_count(force.faction) >= unit_cap_per_player_) {
                ++index;
                continue;
            }
            bool launched = false;
            for (int attempt = 0; attempt < 16 && !launched; ++attempt) {
                const float angle = static_cast<float>(force.order_id + static_cast<uint32_t>(attempt) * 3u) * 2.39996323f;
                const float radius = attempt == 0 ? 0.0f : 30.0f + 12.0f * static_cast<float>(attempt);
                const motion::Angle bearing = to_angle(angle);
                const Fixed reach = to_fixed(radius);
                launched = create_unit_with_type(to_coord(to_fixed(port->berth_x) + mow::sim::cos(bearing) * reach),
                    to_coord(to_fixed(port->berth_y) + mow::sim::sin(bearing) * reach), force.type, force.faction) >= 0;
            }
            if (launched) inbound_forces_.erase(inbound_forces_.begin() + static_cast<std::ptrdiff_t>(index));
            else ++index;
            continue;
        }
        if (force.route_mode == static_cast<uint8_t>(GroundTransport::SEA)) {
            auto& voyage = inbound_forces_[index];
            const Port* port = port_network_.port(voyage.port_id);
            const auto same_voyage = [&](const InboundForce& other) {
                return other.route_mode == static_cast<uint8_t>(GroundTransport::SEA) && !other.naval_build &&
                    other.faction == voyage.faction && other.port_id == voyage.port_id;
            };
            if (voyage.transport == INVALID_ENTITY) {
                // Ready: the cargo ship sails in from the start of the sea lane,
                // taking along other orders for this port that are about to leave.
                if (tick_ >= voyage.launch_tick && port) {
                    const EntityId ship = launch_cargo_ship(voyage.faction, *port);
                    if (ship != INVALID_ENTITY) {
                        voyage.transport = ship;
                        int carried = 1;
                        const uint32_t window = tick_ + static_cast<uint32_t>(kConvoyWindowSeconds * 20.0f);
                        for (size_t other = 0; other < inbound_forces_.size() && carried < kShipCapacity; ++other) {
                            auto& candidate = inbound_forces_[other];
                            if (other == index || !same_voyage(candidate) || candidate.transport != INVALID_ENTITY ||
                                candidate.launch_tick > window) continue;
                            candidate.transport = ship;
                            ++carried;
                        }
                    }
                }
                ++index;
                continue;
            }
            const EntityId ship = voyage.transport;
            const auto* position = component_manager_.get_component<Position>(ship);
            if (!position || get_unit_is_dead(ship)) {
                // The ship is lost with everything aboard; it counts as one loss.
                ++ships_lost_[static_cast<size_t>(voyage.faction)];
                std::erase_if(inbound_forces_, [ship](const InboundForce& other) { return other.transport == ship; });
                index = 0;
                continue;
            }
            if (!port) {
                ++index;
                continue;
            }
            const auto distance = motion::distance_between(position->x, position->y, port->berth_x, port->berth_y);
            const auto* data = component_manager_.get_component<UnitData>(ship);
            const float speed = std::max(data ? data->speed : 7.0f, 1.0f);
            voyage.arrive_tick = tick_ + static_cast<uint32_t>(std::ceil(std::max(0.0f, distance - kPortBerthRadius) / speed * 20.0f));
            // A ship waits at the berth until its side holds the port and there is room.
            if (distance <= kPortBerthRadius && port->owner == static_cast<int>(voyage.faction) && !port->destroyed) {
                bool all_ashore = true;
                const size_t aboard_before = inbound_forces_.size();
                for (size_t aboard = 0; aboard < inbound_forces_.size();) {
                    if (inbound_forces_[aboard].transport != ship) {
                        ++aboard;
                        continue;
                    }
                    const InboundForce cargo = inbound_forces_[aboard];
                    if (unit_count(cargo.faction) < unit_cap_per_player_ && unload_at_port(cargo, *port)) {
                        inbound_forces_.erase(inbound_forces_.begin() + static_cast<std::ptrdiff_t>(aboard));
                    } else {
                        all_ashore = false;
                        ++aboard;
                    }
                }
                if (all_ashore) destroy_unit(ship);
                // The list changed if anything came ashore: start the pass again.
                // Otherwise the ship is waiting for room, and the pass moves on.
                if (inbound_forces_.size() != aboard_before) index = 0;
                else ++index;
                continue;
            }
            ++index;
            continue;
        }
        // A force waits for an intact terminal if its route becomes unavailable.
        bool terminal_ready = false;
        if (force.route_mode == static_cast<uint8_t>(GroundTransport::AIR)) {
            terminal_ready = landing_site(force.faction, site_x, site_y);
        } else if (force.route_mode <= static_cast<uint8_t>(GroundTransport::RAIL)) {
            const auto route = transport_route(force.faction, static_cast<GroundTransport>(force.route_mode));
            terminal_ready = route.enabled && is_land_position(route.terminal_x, route.terminal_y);
            site_x = route.terminal_x;
            site_y = route.terminal_y;
        }
        if (force.arrive_tick > tick_ || !terminal_ready ||
            unit_count(force.faction) >= unit_cap_per_player_) {
            ++index;
            continue;
        }
        const int slot = landed[static_cast<size_t>(force.faction)]++;
        // Land in a loose block, spread so arrivals on one tick do not overlap.
        const float spread_x = (static_cast<float>(slot % 6) - 2.5f) * 14.0f;
        const float spread_y = static_cast<float>(slot / 6) * 14.0f;
        // A force is only taken off the list once it is on the ground: if its
        // spot is refused, it tries the site itself, then circles and retries.
        const float attempts[][2] = {{spread_x, spread_y}, {0.0f, 0.0f}, {spread_x, -spread_y}, {-30.0f, 30.0f}};
        bool landed_ok = false;
        for (const auto& offset : attempts) {
            if (create_unit_with_type(site_x + offset[0], site_y + offset[1], force.type, force.faction) >= 0) {
                landed_ok = true;
                break;
            }
        }
        if (landed_ok) {
            inbound_forces_.erase(inbound_forces_.begin() + static_cast<std::ptrdiff_t>(index));
        } else {
            --landed[static_cast<size_t>(force.faction)];
            ++index;
        }
    }
}

// Parachutes drift, so each unit comes down on its own spot around the drop
// point: a sunflower spiral by order, with the radius varied by a fixed hash so
// the drop is scattered but the same in every playback. A spot a unit cannot
// stand on is passed over for the next one out, then the point itself.
bool Simulation::land_paradrop(const InboundForce& force) {
    constexpr float kGoldenAngle = 2.39996323f;
    // Each unit of a stick has its own place in the sequence; the first of a
    // drop keeps the drop's own number, so single drops land where they did.
    const uint32_t sequence = force.drop_sequence + static_cast<uint32_t>(force.dropped) * 5u;
    uint32_t hash = sequence * 2654435761u;
    hash ^= hash >> 15;
    for (int attempt = 0; attempt < 12; ++attempt) {
        const float turn = static_cast<float>(sequence + static_cast<uint32_t>(attempt) * 7u);
        const float spread = 0.35f + 0.65f * static_cast<float>((hash >> 8) % 1000u) / 1000.0f;
        const float radius = kParadropScatterMeters * spread * std::min(1.0f, 0.4f + 0.1f * static_cast<float>(attempt));
        const motion::Angle bearing = to_angle(turn * kGoldenAngle);
        const Fixed reach = to_fixed(radius);
        const Coord x = to_coord(to_fixed(force.drop_x) + mow::sim::cos(bearing) * reach);
        const Coord y = to_coord(to_fixed(force.drop_y) + mow::sim::sin(bearing) * reach);
        if (!is_land_position(x, y) || !pathfinding_.is_walkable(pathfinding_.to_grid_x(x), pathfinding_.to_grid_y(y))) continue;
        if (create_unit_with_type(x, y, force.type, force.faction) >= 0) return true;
    }
    return create_unit_with_type(force.drop_x, force.drop_y, force.type, force.faction) >= 0;
}

void Simulation::install_fob(EntityId entity, float x, float y, InstallationType installation_type) {
    auto* faction = component_manager_.get_component<Faction>(entity);
    if (!faction) return;
    
    static constexpr float FOB_CONSTRUCTION_COST_METAL = 500.0f;
    static constexpr float FOB_CONSTRUCTION_COST_ENERGY = 250.0f;
    
    // Deduct resources from faction's economy
    if (!production_manager_.deduct_faction_resources(faction->faction_id, FOB_CONSTRUCTION_COST_METAL, FOB_CONSTRUCTION_COST_ENERGY)) {
        return;
    }
    
    // Add installation with construction tracking
    territorial_control_.add_installation(x, y, installation_type, faction->faction_id);
}

void Simulation::requisition_unit(EntityId entity, float x, float y, UnitType unit_type) {
    auto* faction = component_manager_.get_component<Faction>(entity);
    if (!faction) return;
    
    auto line_id = production_manager_.faction_line(faction->faction_id);
    if (line_id == INVALID_ENTITY) return;
    
    production_manager_.queue_requisition(line_id, faction->faction_id, unit_type, x, y);
}

void Simulation::harvest_resource(EntityId entity, float x, float y) {
    if (const EntityId depot = production_manager_.fuel_depot_at(x, y); depot != INVALID_ENTITY) {
        // A depot changes hands when a unit reaches it, not when one is ordered to.
        std::erase_if(fuel_captures_, [entity](const FuelCapture& capture) { return capture.unit == entity; });
        std::erase_if(site_captures_, [entity](const SiteCapture& capture) { return capture.unit == entity; });
        if (component_manager_.get_component<Faction>(entity)) {
            const auto& node = production_manager_.resource_nodes().at(depot);
            fuel_captures_.push_back({entity, depot});
            move_unit(entity, node.x, node.y);
        }
        return;
    }
    EntityId extractor_id, node_id;
    if (!production_manager_.find_or_create_extractor(x, y, extractor_id, node_id)) {
        return;
    }
    const auto* faction = component_manager_.get_component<Faction>(entity);
    if (!faction || production_manager_.faction_line(faction->faction_id) == INVALID_ENTITY) return;
    if (production_manager_.extractors().find(extractor_id) == production_manager_.extractors().end()) return;
    // A field facility is a territorial objective. It changes hands when the
    // unit reaches it (update_site_captures), and a redirected unit gives up.
    std::erase_if(fuel_captures_, [entity](const FuelCapture& capture) { return capture.unit == entity; });
    std::erase_if(site_captures_, [entity](const SiteCapture& capture) { return capture.unit == entity; });
    site_captures_.push_back({entity, node_id, extractor_id});
    move_unit(entity, x, y);
}

// Claiming a site reroutes its single shared Materials output to the
// claimant's command storage.
void Simulation::update_site_captures() {
    std::erase_if(site_captures_, [this](const SiteCapture& capture) {
        const auto node = production_manager_.resource_nodes().find(capture.node);
        const auto extractor = production_manager_.extractors().find(capture.extractor);
        const auto* position = component_manager_.get_component<Position>(capture.unit);
        const auto* faction = component_manager_.get_component<Faction>(capture.unit);
        const auto* health = component_manager_.get_component<Health>(capture.unit);
        if (node == production_manager_.resource_nodes().end() || extractor == production_manager_.extractors().end() ||
            !position || !faction || (health && health->is_dead)) return true;
        if (motion::in_reach(position->x, position->y, node->second.x, node->second.y, kSiteCaptureRadius)) {
            extractor->second.storage_id = production_manager_.faction_line(faction->faction_id);
            component_manager_.add_component(capture.unit, Harvester{capture.node, 0.0f, 0.0f});
            return true;
        }
        const auto target = orders_.move_targets.find(capture.unit);
        return target == orders_.move_targets.end() ||
            !motion::in_reach(target->second.arrival.x, target->second.arrival.y, node->second.x, node->second.y, kSiteCaptureRadius);
    });
}

std::vector<MaterialSiteStatus> Simulation::material_sites() const {
    std::vector<MaterialSiteStatus> sites;
    for (const auto& [id, node] : production_manager_.resource_nodes()) {
        if (node.type == ResourceNode::Type::ENERGY) continue;
        MaterialSiteStatus status{id, node.x, node.y};
        for (const auto& [extractor_id, extractor] : production_manager_.extractors()) {
            (void)extractor_id;
            if (extractor.resource_node_id != id || extractor.storage_id == INVALID_ENTITY) continue;
            for (size_t faction = 0; faction < FACTION_COUNT; ++faction) {
                if (production_manager_.faction_line(static_cast<FactionId>(faction)) == extractor.storage_id) status.owner = static_cast<int>(faction);
            }
        }
        for (const auto& capture : site_captures_) {
            const auto* faction = component_manager_.get_component<Faction>(capture.unit);
            if (capture.node != id || !faction) continue;
            status.capturing = true;
            status.capturing_faction = static_cast<int>(faction->faction_id);
        }
        sites.push_back(status);
    }
    std::sort(sites.begin(), sites.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    return sites;
}

bool Simulation::destroy_resource_site(EntityId entity, float x, float y) {
    if (!component_manager_.get_component<Faction>(entity)) return false;
    if (const EntityId depot = production_manager_.fuel_depot_at(x, y); depot != INVALID_ENTITY) {
        const auto* position = component_manager_.get_component<Position>(entity);
        const auto& node = production_manager_.resource_nodes().at(depot);
        if (!position || !motion::in_reach(position->x, position->y, node.x, node.y, kFuelDepotCaptureRadius)) {
            return false;
        }
    }
    return production_manager_.destroy_resource_site(x, y);
}

void Simulation::defend_area(EntityId entity, float x, float y) {
    stop_unit(entity);
    FactionId faction = FactionId::ELITE_PRECISION;
    auto* faction_comp = component_manager_.get_component<Faction>(entity);
    if (faction_comp) faction = faction_comp->faction_id;
    EntityId nearest_enemy = find_nearest_visible_enemy(faction, x, y, 80.0f);
    if (nearest_enemy == 0) {
        move_unit(entity, x, y);
    } else {
        const auto* enemy_pos = component_manager_.get_component<Position>(nearest_enemy);
        if (enemy_pos) {
            const Fixed dx = to_fixed(enemy_pos->x) - to_fixed(x), dy = to_fixed(enemy_pos->y) - to_fixed(y);
            const Fixed dist = motion::length(dx, dy);
            if (dist > Fixed::zero()) {
                // 30 m from the spot, toward the enemy.
                const Fixed stand = Fixed::from_int(30);
                move_unit(entity, to_coord(to_fixed(x) + dx * stand / dist), to_coord(to_fixed(y) + dy * stand / dist));
            }
        }
    }
}


bool Simulation::is_visible_to(FactionId faction, EntityId target) const {
    const auto* position = component_manager_.get_component<Position>(target);
    const auto* hp = component_manager_.get_component<Health>(target);
    if (!position || !hp || hp->is_dead || hp->current <= 0) return false;
    if (vision_active_) return is_watched(faction, target, position->x, position->y);
    return is_position_visible_to(faction, position->x, position->y);
}

EntityId Simulation::find_nearest_visible_enemy(FactionId faction, float x, float y, float max_range) const {
    EntityId nearest = 0;
    const Fixed from_x = to_fixed(x), from_y = to_fixed(y);
    // The distance to beat: the range itself, then the nearest enemy found. Compared exactly.
    Fixed best_x = mow::sim::min(mow::sim::max(to_fixed(max_range), Fixed::zero()), Fixed::from_int(40000));
    Fixed best_y;
    
    for (auto enemy : spatial_grid().query_in_region(x, y, max_range)) {
        const auto* enemy_faction = component_manager_.get_component<Faction>(enemy);
        const auto* health = component_manager_.get_component<Health>(enemy);
        if (!enemy_faction || !health || health->is_dead || health->current <= 0) continue;
        if (enemy_faction->faction_id == faction) continue;
        
        const auto* position = component_manager_.get_component<Position>(enemy);
        if (!position) continue;
        
        const Fixed dx = to_fixed(position->x) - from_x, dy = to_fixed(position->y) - from_y;
        if (motion::squared_less(dx, dy, best_x, best_y) &&
            (!vision_active_ || is_watched(faction, enemy, position->x, position->y))) {
            best_x = dx;
            best_y = dy;
            nearest = enemy;
        }
    }
    return nearest;
}

bool Simulation::is_position_visible_to(FactionId faction, float x, float y) const {
    if (!is_finite(x) || !is_finite(y)) return false;
    if (vision_active_) return vision_map_.visible(faction, x, y);
    // Whether (x, y) lies within `reach` of a point.
    const auto reaches = [at_x = to_fixed(x), at_y = to_fixed(y)](Coord from_x, Coord from_y, Coord reach) {
        return motion::within(to_fixed(from_x) - at_x, to_fixed(from_y) - at_y, to_fixed(reach));
    };
    for (const auto& source : vision_sources_) {
        if (source.faction == faction && reaches(source.x, source.y, source.radius)) return true;
    }
    if (combat_observers_active_) {
        const size_t index = static_cast<size_t>(faction);
        if (index >= combat_observers_.size()) return false;
        for (const auto observer : combat_observers_[index]) {
            const auto* health = component_manager_.get_component<Health>(observer);
            const auto* sensor = component_manager_.get_component<UnitData>(observer);
            const auto* weapon = component_manager_.get_component<Weapon>(observer);
            const auto* origin = component_manager_.get_component<Position>(observer);
            if (!health || health->is_dead || health->current <= 0 || !origin) continue;
            const auto range = sensor ? sensor->view_range : (weapon ? weapon->range : 0);
            if (is_finite(range) && range > 0 && reaches(origin->x, origin->y, range)) return true;
        }
        return false;
    }
    for (auto observer : entity_manager_.get_entities()) {
        const auto* owner = component_manager_.get_component<Faction>(observer);
        const auto* health = component_manager_.get_component<Health>(observer);
        const auto* sensor = component_manager_.get_component<UnitData>(observer);
        const auto* weapon = component_manager_.get_component<Weapon>(observer);
        const auto* origin = component_manager_.get_component<Position>(observer);
        if (!owner || owner->faction_id != faction || !health || health->is_dead || health->current <= 0 || !origin) continue;
        // Legacy untyped benchmark units use weapon range as their sensor.
        const float range = sensor ? sensor->view_range : (weapon ? weapon->range : 0);
        const float dx = origin->x - x, dy = origin->y - y;
        if (std::isfinite(range) && range > 0 && dx*dx + dy*dy <= range*range) return true;
    }
    return false;
}

bool Simulation::validate_command(const InputCommand& cmd, uint32_t execution_tick) const {
    // A cargo aircraft flies straight to its destination and takes no orders.
    // A recon plane's flight plan is only its default: an order replaces it.
    if (const auto* cargo = component_manager_.get_component<UnitData>(cmd.entity_id)) {
        const auto prototype = get_unit_prototypes().find(static_cast<UnitType>(cargo->unit_type));
        if (prototype != get_unit_prototypes().end() && prototype->second.cargo_transport) return false;
    }
    if (cmd.tick_id != execution_tick || cmd.player_id > 2 ||
        cmd.cmd_type > static_cast<uint8_t>(CommandType::ENGINEER_BUILD) ||
        cmd.cmd_type == RETIRED_RESEARCH_COMMAND) {
        log_message("VALIDATE_FAIL: tick_id mismatch or invalid player_id/cmd_type (entity=%u player=%u tick=%u exec=%u type=%u)\n", cmd.entity_id, cmd.player_id, cmd.tick_id, execution_tick, cmd.cmd_type);
        return false;
    }
    const auto* owner = component_manager_.get_component<Faction>(cmd.entity_id);
    const auto* health = component_manager_.get_component<Health>(cmd.entity_id);
    if (!owner) {
        log_message("VALIDATE_FAIL: no Faction component (entity=%u)\n", cmd.entity_id);
        return false;
    }
    if (static_cast<uint8_t>(owner->faction_id) != cmd.player_id) {
        log_message("VALIDATE_FAIL: faction mismatch (entity=%u faction=%u player=%u)\n", cmd.entity_id, static_cast<uint8_t>(owner->faction_id), cmd.player_id);
        return false;
    }
    if (!health || health->is_dead || health->current <= 0) {
        log_message("VALIDATE_FAIL: no Health or dead (entity=%u current=%.1f is_dead=%d)\n", cmd.entity_id, health ? health->current : -1.0f, health ? health->is_dead : -1);
        return false;
    }
    if (cmd.cmd_type == static_cast<uint8_t>(CommandType::HARVEST)) {
        if ((cmd.extra & POWER_ORDER_FLAG) == 0) return cmd.extra == 0;
        return (cmd.extra & ~(POWER_ORDER_FLAG | 0x00FFFFFFu)) == 0 &&
            power_order_refusal(cmd.entity_id, static_cast<PowerOrder>((cmd.extra >> 16) & 0xFFu), cmd.extra & 0xFFFFu).empty();
    }
    const auto type = static_cast<CommandType>(cmd.cmd_type);
    // BUILD carries the player-selected rally/output target. It is not a
    // movement target, but it is authoritative production data and must reach
    // the queue unchanged.
    if (type != CommandType::MOVE && type != CommandType::PATROL && type != CommandType::DEFEND &&
        type != CommandType::BUILD && type != CommandType::INSTALL &&
        type != CommandType::QUEUE_UNIT && type != CommandType::QUEUE_ROAD && type != CommandType::DESTROY_SITE &&
        type != CommandType::SELECT_REINFORCEMENT_ZONE && type != CommandType::ENGINEER_BUILD &&
        (cmd.target_x != 0 || cmd.target_y != 0)) {
        log_message("VALIDATE_FAIL: invalid target for command type (entity=%u type=%u target=(%d,%d))\n", cmd.entity_id, cmd.cmd_type, cmd.target_x, cmd.target_y);
        return false;
    }
    if (type == CommandType::QUEUE_UNIT || type == CommandType::SELECT_REINFORCEMENT_ZONE ||
        type == CommandType::REQUEST_REINFORCEMENT) {
        // Faction orders come from the command post. Whether the order can be
        // carried out is decided when it runs, with the refusal rules.
        const bool from_post = production_manager_.faction_line(owner->faction_id) == static_cast<EntityId>(cmd.entity_id);
        const bool extra_ok = type == CommandType::QUEUE_UNIT ? cmd.extra <= 255 : cmd.extra == 0;
        const bool target_ok = type != CommandType::REQUEST_REINFORCEMENT || (cmd.target_x == 0 && cmd.target_y == 0);
        const bool ok = from_post && extra_ok && target_ok;
        if (!ok) log_message("VALIDATE_FAIL: faction order must come from the command post (entity=%u type=%u extra=%u)\n", cmd.entity_id, cmd.cmd_type, cmd.extra);
        return ok;
    }
    if (type == CommandType::ENGINEER_BUILD) {
        const uint32_t build_type = cmd.extra & 0xFFFFu;
        const bool known = build_type < 100 ? true : build_type - 100 <= 3;
        const bool ok = is_construction_unit(cmd.entity_id) && (cmd.extra & ~(0xFFFFu | ENGINEER_BUILD_QUEUE_FLAG)) == 0 && known && build_type <= 255 + 100;
        if (!ok) log_message("VALIDATE_FAIL: build order needs a construction unit and a known build (entity=%u extra=%u)\n", cmd.entity_id, cmd.extra);
        return ok;
    }
    if (type == CommandType::QUEUE_ROAD) {
        const bool ok = component_manager_.get_component<GroundSteering>(cmd.entity_id) != nullptr;
        if (!ok) log_message("VALIDATE_FAIL: road order needs a ground unit (entity=%u)\n", cmd.entity_id);
        return ok;
    }
    if (type == CommandType::DESTROY_SITE) return cmd.extra == 0;
    const auto* unit = component_manager_.get_component<UnitData>(cmd.entity_id);
    if (type == CommandType::ATTACK) {
        const auto* target = component_manager_.get_component<Faction>(cmd.extra);
        const auto* hp = component_manager_.get_component<Health>(cmd.extra);
        // A weapon is only ordered onto what it can engage: no tank guns at jets.
        const auto* weapon = component_manager_.get_component<Weapon>(cmd.entity_id);
        return target && hp && !hp->is_dead && hp->current > 0 && target->faction_id != owner->faction_id &&
               weapon && weapon_reaches(weapon->hits_ground, weapon->hits_air, is_air_target(component_manager_, cmd.extra)) &&
               is_visible_to(owner->faction_id, cmd.extra);
    }
    if (type == CommandType::STOP) {
        if (cmd.extra != 0) {
            log_message("VALIDATE_FAIL: STOP extra != 0 (entity=%u extra=%u)\n", cmd.entity_id, cmd.extra);
            return false;
        }
        return true;
    }
    if (type == CommandType::RETURN) {
        if (cmd.extra != 0) {
            log_message("VALIDATE_FAIL: RETURN extra != 0 (entity=%u extra=%u)\n", cmd.entity_id, cmd.extra);
            return false;
        }
        if (const auto* vessel=component_manager_.get_component<NavalVessel>(cmd.entity_id)) {
            const auto base=production_manager_.faction_line(owner->faction_id);
            const auto* base_hp=component_manager_.get_component<Health>(base);
            const auto* position=component_manager_.get_component<Position>(base);
            const auto funds=production_manager_.storages().find(base);
            if(!base_hp || base_hp->is_dead || !position || funds==production_manager_.storages().end()) {
                log_message("VALIDATE_FAIL: RETURN naval base check failed (entity=%u base=%u)\n", cmd.entity_id, base);
                return false;
            }
            const EntityId naval_base=const_cast<LogisticsManager&>(logistics_manager_).find_nearest_recovery_facility(
                vessel->x, vessel->y, RecoveryFacility::Type::NAVAL_BASE, cmd.entity_id
            );
            const auto* facility=component_manager_.get_component<RecoveryFacility>(naval_base);
            const float dx=facility ? vessel->x-facility->x : std::numeric_limits<float>::infinity();
            const float dy=facility ? vessel->y-facility->y : std::numeric_limits<float>::infinity();
            const float needed_fuel = std::max(0.0f, vessel->max_fuel - vessel->fuel);
            const float material_cost = needed_fuel * 0.1f;
            bool ok = facility && dx*dx+dy*dy<=facility->max_recovery_distance*facility->max_recovery_distance &&
                funds->second.energy_storage>=needed_fuel && funds->second.metal_storage>=material_cost;
            if (!ok) log_message("VALIDATE_FAIL: RETURN naval position/fuel check failed (entity=%u dist=%.2f fuel=%.2f)\n", cmd.entity_id, sqrt(dx*dx+dy*dy), funds->second.energy_storage - vessel->max_fuel + vessel->fuel);
            return ok;
        }

        const auto* aircraft = component_manager_.get_component<Aircraft>(cmd.entity_id);
        bool ok = aircraft && aircraft->status != Aircraft::Status::CRASHED;
        if (!ok) log_message("VALIDATE_FAIL: RETURN aircraft check failed (entity=%u has_aircraft=%d status=%d)\n", cmd.entity_id, !!aircraft, aircraft ? (int)aircraft->status : -1);
        return ok;
    }
    if (type == CommandType::BUILD && (cmd.extra & STRUCTURE_ORDER_FLAG) != 0) {
        // A structure order: the low byte is the structure, and only a
        // construction unit or the command post may give it. The site is checked again when the
        // order runs, because the ground can change in between.
        const uint32_t structure = cmd.extra & ~STRUCTURE_ORDER_FLAG;
        const bool ok = structure <= 3 && (is_construction_unit(cmd.entity_id) ||
                                           production_manager_.faction_line(owner->faction_id) == static_cast<EntityId>(cmd.entity_id));
        if (!ok) log_message("VALIDATE_FAIL: structure order needs a construction unit (entity=%u extra=%u)\n", cmd.entity_id, cmd.extra);
        return ok;
    }
    if (type == CommandType::BUILD && (cmd.extra == FUEL_SHIPMENT_ORDER_FLAG || cmd.extra == (FUEL_SHIPMENT_ORDER_FLAG | SEA_DELIVERY_ORDER_FLAG))) {
        const bool ok = production_manager_.faction_line(owner->faction_id) == static_cast<EntityId>(cmd.entity_id);
        if (!ok) log_message("VALIDATE_FAIL: fuel shipment order must come from the command post (entity=%u)\n", cmd.entity_id);
        return ok;
    }
    if (type == CommandType::BUILD && (cmd.extra & PARADROP_ORDER_FLAG) != 0) {
        // A paratroop drop is ordered from the command post. Whether it can
        // fly is decided when it runs, with the refusal rules above.
        const uint32_t stick = (cmd.extra >> PARADROP_COUNT_SHIFT) & 0xFFu;
        const bool ok = (cmd.extra & ~(PARADROP_ORDER_FLAG | (0xFFu << PARADROP_COUNT_SHIFT))) <= 255 &&
                        stick <= static_cast<uint32_t>(kMaxParadropStick) &&
                        production_manager_.faction_line(owner->faction_id) == static_cast<EntityId>(cmd.entity_id);
        if (!ok) log_message("VALIDATE_FAIL: paradrop order must come from the command post (entity=%u extra=%u)\n", cmd.entity_id, cmd.extra);
        return ok;
    }
    if (type == CommandType::BUILD && (cmd.extra & NAVAL_ORDER_FLAG) != 0) {
        const bool ok = (cmd.extra & ~(NAVAL_ORDER_FLAG | 0xFFu)) == 0 &&
            production_manager_.faction_line(owner->faction_id) == static_cast<EntityId>(cmd.entity_id) &&
            naval_order_refusal(owner->faction_id, static_cast<UnitType>(cmd.extra & 0xFFu)).empty();
        if (!ok) log_message("VALIDATE_FAIL: warship order refused (entity=%u extra=%u)\n", cmd.entity_id, cmd.extra);
        return ok;
    }
    if (type == CommandType::BUILD && (cmd.extra & SEA_DELIVERY_ORDER_FLAG) != 0) {
        const bool ok = (cmd.extra & ~(SEA_DELIVERY_ORDER_FLAG | 0xFFFFu)) == 0 &&
            production_manager_.faction_line(owner->faction_id) == static_cast<EntityId>(cmd.entity_id) &&
            sea_delivery_refusal(owner->faction_id, static_cast<UnitType>(cmd.extra & 0xFFu), (cmd.extra >> 8) & 0xFFu).empty();
        if (!ok) log_message("VALIDATE_FAIL: sea delivery refused (entity=%u extra=%u)\n", cmd.entity_id, cmd.extra);
        return ok;
    }
    if (type == CommandType::BUILD &&
        (cmd.extra & (ROAD_DELIVERY_ORDER_FLAG | RAIL_DELIVERY_ORDER_FLAG)) != 0) {
        const bool road = (cmd.extra & ROAD_DELIVERY_ORDER_FLAG) != 0;
        const uint32_t flag = road ? ROAD_DELIVERY_ORDER_FLAG : RAIL_DELIVERY_ORDER_FLAG;
        const auto mode = road ? GroundTransport::ROAD : GroundTransport::RAIL;
        return (cmd.extra & ~(flag | 0xFFu)) == 0 &&
            production_manager_.faction_line(owner->faction_id) == static_cast<EntityId>(cmd.entity_id) &&
            delivery_refusal_via(owner->faction_id, static_cast<UnitType>(cmd.extra & 0xFFu), mode).empty();
    }
    if (type == CommandType::BUILD) {
        bool ok = cmd.extra <= 255 && production_manager_.can_queue_unit(cmd.entity_id, owner->faction_id, static_cast<UnitType>(cmd.extra));
        const auto prototype = get_unit_prototypes().find(static_cast<UnitType>(cmd.extra));
        if (ok && prototype != get_unit_prototypes().end() && prototype->second.is_aircraft && prototype->second.requires_runway &&
            prototype->second.recon_loiter_seconds <= 0.0f)
            ok = territorial_control_.has_active_installation(owner->faction_id, InstallationType::AIRFIELD);
        if (!ok) log_message("VALIDATE_FAIL: BUILD check failed (entity=%u extra=%u type=%u)\n", cmd.entity_id, cmd.extra, static_cast<unsigned>(cmd.extra));
        return ok;
    }
    if (type == CommandType::INSTALL) {
        if (cmd.extra != static_cast<uint32_t>(InstallationType::FORWARD_OPERATING_BASE) ||
            !territorial_control_.has_capability(Entity{cmd.entity_id}, SeizureCapability::CONSTRUCT_FOB)) {
            log_message("VALIDATE_FAIL: INSTALL requires FOB capability (entity=%u extra=%u)\n", cmd.entity_id, cmd.extra);
            return false;
        }
        const float install_x = static_cast<float>(cmd.target_x) / command_position_scale_;
        const float install_y = static_cast<float>(cmd.target_y) / command_position_scale_;
        if (!is_land_position(install_x, install_y)) return false;
        return true;
    }
    if (unit && unit->speed <= 0) {
        log_message("VALIDATE_FAIL: unit speed <= 0 (entity=%u speed=%.1f)\n", cmd.entity_id, unit->speed);
        return false;
    }
    const auto& navigation = navigation_for(cmd.entity_id);
    const float x = static_cast<float>(cmd.target_x) / command_position_scale_;
    const float y = static_cast<float>(cmd.target_y) / command_position_scale_;
    if (type != CommandType::DEFEND && type != CommandType::HARVEST) {
        int gx = navigation.to_grid_x(x);
        int gy = navigation.to_grid_y(y);
        if (!navigation.is_walkable(gx, gy)) {
            return false;
        }
    }
    if (type == CommandType::MOVE) {
        if ((cmd.extra & MOVE_QUEUE_FLAG) != 0) {
            const auto queue = orders_.queued_moves.find(cmd.entity_id);
            const std::size_t held = (orders_.move_targets.count(cmd.entity_id) ? 1u : 0u) +
                (queue == orders_.queued_moves.end() ? 0u : queue->second.size());
            if (held >= MAX_MOVE_WAYPOINTS) {
                log_message("VALIDATE_FAIL: MOVE queue full (entity=%u)\n", cmd.entity_id);
                return false;
            }
        }
        if ((cmd.extra & ~MOVE_QUEUE_FLAG) > 10000) {
            log_message("VALIDATE_FAIL: MOVE spacing > 10000 (entity=%u spacing=%u)\n", cmd.entity_id, cmd.extra);
            return false;
        }
        return true;
    }
    if (cmd.extra != 0) {
        log_message("VALIDATE_FAIL: non-MOVE command extra != 0 (entity=%u extra=%u)\n", cmd.entity_id, cmd.extra);
        return false;
    }
    return true;
}

size_t Simulation::submit_commands(const std::vector<InputCommand>& commands) {
    if (commands.empty() || commands.size() > MAX_COMMANDS_PER_TICK) return 0;
    if (command_manager_.local_command_count() + commands.size() > MAX_COMMANDS_PER_TICK * 2) return 0;
    std::vector<EntityId> ids;
    ids.reserve(commands.size());
    for (const auto& command : commands) {
        if (!validate_command(command, tick_ + 1)) return 0;
        ids.push_back(command.entity_id);
    }
    std::sort(ids.begin(), ids.end());
    if (std::adjacent_find(ids.begin(), ids.end()) != ids.end()) return 0;
    bool success = command_manager_.inject_local_commands(commands);
    return success ? commands.size() : 0;
}

size_t Simulation::issue_commands(const std::vector<EntityId>& entities, FactionId player,
                                 CommandType type, float x, float y, uint32_t extra) {
    int16_t encoded_x, encoded_y;
    const auto encode_position = [this](float value, int16_t& encoded) {
        if (!std::isfinite(value)) return false;
        const float scaled = std::round(value * command_position_scale_);
        if (scaled < static_cast<float>(std::numeric_limits<int16_t>::min()) ||
            scaled > static_cast<float>(std::numeric_limits<int16_t>::max())) return false;
        encoded = static_cast<int16_t>(scaled);
        return true;
    };
    if (!encode_position(x, encoded_x) || !encode_position(y, encoded_y) || entities.size() > MAX_COMMANDS_PER_TICK) return 0;
    std::vector<InputCommand> commands;
    commands.reserve(entities.size());
    for (auto id : entities) {
        InputCommand command{};
        command.entity_id = id;
        command.player_id = static_cast<uint8_t>(player);
        command.cmd_type = static_cast<uint8_t>(type);
        command.tick_id = tick_ + 1;
        command.target_x = encoded_x;
        command.target_y = encoded_y;
        command.extra = extra;
        commands.push_back(command);
    }
    return submit_commands(commands);
}

size_t Simulation::issue_move_commands(const std::vector<EntityId>& ids, FactionId player,
                                      float x, float y, float spacing, bool queued) {
    if (!std::isfinite(spacing) || spacing < movement::kMinimumFormationSpacingMeters ||
        spacing > movement::kMaximumFormationSpacingMeters) return 0;
    return issue_commands(ids, player, CommandType::MOVE, x, y,
                          static_cast<uint32_t>(std::round(spacing * command_position_scale_)) |
                              (queued ? MOVE_QUEUE_FLAG : 0u));
}
size_t Simulation::issue_stop_commands(const std::vector<EntityId>& ids, FactionId player) {
    return issue_commands(ids, player, CommandType::STOP);
}
size_t Simulation::issue_attack_commands(const std::vector<EntityId>& ids, FactionId player, EntityId target) {
    return issue_commands(ids, player, CommandType::ATTACK, 0, 0, target);
}
size_t Simulation::issue_patrol_commands(const std::vector<EntityId>& ids, FactionId player, float x, float y) {
    return issue_commands(ids, player, CommandType::PATROL, x, y);
}
size_t Simulation::issue_return_commands(const std::vector<EntityId>& ids, FactionId player) {
    return issue_commands(ids, player, CommandType::RETURN);
}
size_t Simulation::issue_build_commands(const std::vector<EntityId>& ids, FactionId player,
                                       float x, float y, int64_t unit_type) {
    if (unit_type < 0 || unit_type > 255) return 0;
    return issue_commands(ids, player, CommandType::BUILD, x, y, static_cast<uint32_t>(unit_type));
}
size_t Simulation::issue_structure_command(EntityId engineer, FactionId faction, uint8_t structure_type,
                                           float x, float y) {
    if (structure_type > 3) return 0;
    return issue_commands({engineer}, faction, CommandType::BUILD, x, y, STRUCTURE_ORDER_FLAG | structure_type);
}

std::string Simulation::structure_order_refusal(FactionId faction, uint8_t structure_type, Coord x, Coord y) const {
    if (structure_type > 3) return "UNKNOWN STRUCTURE";
    const EntityId line = production_manager_.faction_line(faction);
    if (line == INVALID_ENTITY) return "NO COMMAND POST";
    const StructureSite site = assess_structure_site(structure_type, x, y);
    if (!site.buildable) return "SITE NOT BUILDABLE";
    if (!production_manager_.can_queue_structure(line, faction, structure_type, site.material, site.fuel, site.earthworks ? 1 : 0)) {
        return "CANNOT AFFORD OR QUEUE THIS STRUCTURE";
    }
    return {};
}

size_t Simulation::issue_faction_structure_command(FactionId faction, uint8_t structure_type, Coord x, Coord y) {
    if (!structure_order_refusal(faction, structure_type, x, y).empty()) return 0;
    return issue_commands({production_manager_.faction_line(faction)}, faction, CommandType::BUILD, x, y,
                          STRUCTURE_ORDER_FLAG | structure_type);
}

std::string Simulation::unit_order_refusal(FactionId faction, UnitType type) const {
    if (needs_delivery(type)) return delivery_refusal(faction, type);
    const EntityId line = production_manager_.faction_line(faction);
    if (line == INVALID_ENTITY) return "NO COMMAND POST";
    if (!production_manager_.can_queue_unit(line, faction, type)) return "CANNOT QUEUE THIS UNIT";
    return {};
}

size_t Simulation::issue_queue_unit_command(FactionId faction, UnitType type, Coord x, Coord y) {
    if (!unit_order_refusal(faction, type).empty()) return 0;
    return issue_commands({production_manager_.faction_line(faction)}, faction, CommandType::QUEUE_UNIT, x, y,
                          static_cast<uint32_t>(type));
}

std::string Simulation::road_order_refusal(EntityId engineer, FactionId owner, Coord start_x, Coord start_y,
                                           Coord end_x, Coord end_y) const {
    if (!entity_manager_.is_alive(engineer) || component_manager_.get_component<GroundSteering>(engineer) == nullptr) {
        return "NO AVAILABLE ENGINEER";
    }
    const auto* faction = component_manager_.get_component<Faction>(engineer);
    if (!faction || faction->faction_id != owner) return "NOT THIS SIDE'S ENGINEER";
    if (!validate_road_placement(start_x, start_y, end_x, end_y)) return "ROAD CANNOT RUN THERE";
    const auto* funds = production_manager_.tactical_resources(production_manager_.faction_storage(owner));
    if (!funds || funds->materials.current < to_coord(get_road_settings().material_cost)) return "INSUFFICIENT MATERIALS";
    return {};
}

size_t Simulation::issue_queue_road_command(EntityId engineer, FactionId owner, Coord start_x, Coord start_y,
                                            Coord end_x, Coord end_y) {
    if (!road_order_refusal(engineer, owner, start_x, start_y, end_x, end_y).empty()) return 0;
    // The end point rides in `extra` as two int16 at the command scale.
    const auto encode = [this](Coord value, int16_t& encoded) {
        if (!std::isfinite(value)) return false;
        const Coord scaled = std::round(value * command_position_scale_);
        if (scaled < static_cast<Coord>(std::numeric_limits<int16_t>::min()) ||
            scaled > static_cast<Coord>(std::numeric_limits<int16_t>::max())) return false;
        encoded = static_cast<int16_t>(scaled);
        return true;
    };
    int16_t ex = 0, ey = 0;
    if (!encode(end_x, ex) || !encode(end_y, ey)) return 0;
    return issue_commands({engineer}, owner, CommandType::QUEUE_ROAD, start_x, start_y,
                          (static_cast<uint32_t>(static_cast<uint16_t>(ex)) << 16) | static_cast<uint32_t>(static_cast<uint16_t>(ey)));
}

std::string Simulation::destroy_site_refusal(EntityId entity, Coord x, Coord y) const {
    if (!component_manager_.get_component<Faction>(entity)) return "NO SUCH UNIT";
    if (const EntityId depot = production_manager_.fuel_depot_at(x, y); depot != INVALID_ENTITY) {
        const auto* position = component_manager_.get_component<Position>(entity);
        const auto& node = production_manager_.resource_nodes().at(depot);
        if (!position || !motion::in_reach(position->x, position->y, node.x, node.y, kFuelDepotCaptureRadius)) return "TOO FAR FROM THE DEPOT";
    }
    if (production_manager_.resource_site_at(x, y) == INVALID_ENTITY) return "NO SITE THERE";
    return {};
}

size_t Simulation::issue_destroy_site_command(EntityId entity, FactionId faction, Coord x, Coord y) {
    if (!destroy_site_refusal(entity, x, y).empty()) return 0;
    return issue_commands({entity}, faction, CommandType::DESTROY_SITE, x, y);
}

std::string Simulation::reinforcement_zone_refusal(FactionId player, Coord x, Coord y) const {
    if (player != reinforcement_delivery_.owner()) return "NOT THIS SIDE'S DELIVERY";
    if (!reinforcement_delivery_.can_select_airfield()) return "NO DELIVERY TO SELECT FOR";
    Coord airfield_x = 0.0f, airfield_y = 0.0f;
    if (!territorial_control_.get_active_installation_position_near(player, InstallationType::AIRFIELD, x, y, 1000.0f,
                                                                    airfield_x, airfield_y)) return "SELECT A FRIENDLY AIRFIELD";
    return {};
}

size_t Simulation::issue_reinforcement_zone_command(FactionId player, Coord x, Coord y) {
    if (!reinforcement_zone_refusal(player, x, y).empty()) return 0;
    return issue_commands({production_manager_.faction_line(player)}, player, CommandType::SELECT_REINFORCEMENT_ZONE, x, y);
}

std::string Simulation::reinforcement_request_refusal(FactionId player) const {
    if (player != reinforcement_delivery_.owner()) return "NOT THIS SIDE'S DELIVERY";
    const auto& package = reinforcement_delivery_.package();
    const EntityId line = production_manager_.faction_line(player);
    const auto storage = production_manager_.storages().find(line);
    const bool funded = storage != production_manager_.storages().end() &&
        storage->second.tactical.materials.current >= package.material_cost;
    return reinforcement_delivery_.request_refusal(funded, !at_unit_cap(player));
}

size_t Simulation::issue_reinforcement_request_command(FactionId player) {
    if (!reinforcement_request_refusal(player).empty()) return 0;
    return issue_commands({production_manager_.faction_line(player)}, player, CommandType::REQUEST_REINFORCEMENT);
}

std::string Simulation::engineer_build_refusal(EntityId engineer, FactionId faction, uint16_t build_type, Coord x, Coord y) const {
    if (!is_construction_unit(engineer)) return "NOT A CONSTRUCTION UNIT";
    const auto* owner = component_manager_.get_component<Faction>(engineer);
    if (!owner || owner->faction_id != faction) return "NOT THIS SIDE'S ENGINEER";
    if (build_type >= 100) return structure_order_refusal(faction, static_cast<uint8_t>(build_type - 100), x, y);
    if (build_type > 255) return "UNKNOWN BUILD";
    return unit_order_refusal(faction, static_cast<UnitType>(build_type));
}

size_t Simulation::issue_engineer_build_command(EntityId engineer, FactionId faction, uint16_t build_type, Coord x, Coord y, bool queued) {
    if (!engineer_build_refusal(engineer, faction, build_type, x, y).empty()) return 0;
    return issue_commands({engineer}, faction, CommandType::ENGINEER_BUILD, x, y,
                          static_cast<uint32_t>(build_type) | (queued ? ENGINEER_BUILD_QUEUE_FLAG : 0u));
}

namespace {
constexpr Coord kUnitSiteStandoffMeters = 7.0f;       // from the centre of a unit's build site
constexpr Coord kStructureStandoffMargin = 10.0f;     // beyond a structure's clearance edge
constexpr Coord kBuildArrivalMeters = 4.0f;           // how close the engineer must be to place the order
}  // namespace

bool Simulation::start_engineer_build(EntityId engineer, PendingBuild& build) {
    const auto* position = component_manager_.get_component<Position>(engineer);
    if (!position) return false;
    // The direction from the engineer to the site; due +x if it is standing on it.
    Fixed toward_x = to_fixed(build.target.x) - to_fixed(position->x);
    Fixed toward_y = to_fixed(build.target.y) - to_fixed(position->y);
    Fixed length = motion::length(toward_x, toward_y);
    if (length < to_fixed(0.0316227766f)) { toward_x = Fixed::one(); toward_y = Fixed::zero(); length = Fixed::one(); }
    const Coord dx = to_coord(toward_x / length);
    const Coord dy = to_coord(toward_y / length);
    Coord standoff = kUnitSiteStandoffMeters;
    if (build.build_type >= 100) {
        // Stand just past the structure's clearance, on the side the engineer comes from.
        const StructureSiteRules rules = structure_site_rules(static_cast<uint8_t>(build.build_type - 100));
        const Coord cell = pathfinding_.cell_size();
        const Coord half_x = rules.footprint_x * 0.5f + cell * 1.5f;
        const Coord half_y = rules.footprint_y * 0.5f + cell * 1.5f;
        if (half_x > 0.0f && half_y > 0.0f) {
            Coord edge = std::numeric_limits<Coord>::infinity();
            if (std::abs(dx) > 0.0001f) edge = std::min(edge, half_x / std::abs(dx));
            if (std::abs(dy) > 0.0001f) edge = std::min(edge, half_y / std::abs(dy));
            standoff = edge + kStructureStandoffMargin;
        }
    }
    build.approach = Position{build.target.x - dx * standoff, build.target.y - dy * standoff, 0.0f};
    if (!std::isfinite(build.approach.x) || !std::isfinite(build.approach.y)) return false;
    move_unit_with_route(engineer, build.approach.x, build.approach.y,
                         build.approach.x + movement::kMinimumFormationSpacingMeters, build.approach.y + movement::kMinimumFormationSpacingMeters);
    build.started = true;
    return true;
}

void Simulation::order_engineer_build(EntityId engineer, uint16_t build_type, Coord x, Coord y, bool queued) {
    auto& builds = orders_.pending_builds[engineer];
    if (!queued) builds.clear();
    PendingBuild build;
    build.build_type = build_type;
    build.target = Position{x, y, 0.0f};
    const bool first = builds.empty();
    builds.push_back(build);
    if (first && !start_engineer_build(engineer, builds.front())) builds.pop_front();
    if (builds.empty()) orders_.pending_builds.erase(engineer);
}

void Simulation::drop_builds_on_new_order(const InputCommand& cmd) {
    switch (static_cast<CommandType>(cmd.cmd_type)) {
        case CommandType::MOVE: case CommandType::STOP: case CommandType::ATTACK: case CommandType::PATROL:
        case CommandType::DEFEND: case CommandType::HARVEST: case CommandType::RETURN: case CommandType::INSTALL:
            orders_.pending_builds.erase(static_cast<EntityId>(cmd.entity_id));
            break;
        default: break;
    }
}

void Simulation::update_engineer_builds() {
    std::vector<EntityId> finished;
    for (auto& [engineer, builds] : orders_.pending_builds) {  // ascending id
        const auto* position = component_manager_.get_component<Position>(engineer);
        const auto* owner = component_manager_.get_component<Faction>(engineer);
        if (!position || !owner || get_unit_is_dead(engineer)) {
            finished.push_back(engineer);
            continue;
        }
        while (!builds.empty()) {
            PendingBuild& build = builds.front();
            if (!build.started && !start_engineer_build(engineer, build)) {
                builds.pop_front();
                continue;
            }
            const Coord dx = position->x - build.approach.x, dy = position->y - build.approach.y;
            if (dx * dx + dy * dy > kBuildArrivalMeters * kBuildArrivalMeters) break;
            // Arrived: hand the order to the production line, under its usual rules.
            const bool placed = build.build_type >= 100
                ? queue_structure(production_manager_.faction_line(owner->faction_id), owner->faction_id,
                                  static_cast<uint8_t>(build.build_type - 100), build.target.x, build.target.y)
                : order_unit(owner->faction_id, static_cast<UnitType>(build.build_type), build.target.x, build.target.y);
            if (placed) orders_.placed_builds.push_back({engineer, build.build_type, build.target});
            builds.pop_front();  // the next one, if any, starts on the next pass of this loop
        }
        if (builds.empty()) finished.push_back(engineer);
    }
    for (const EntityId engineer : finished) orders_.pending_builds.erase(engineer);
}

bool Simulation::is_construction_unit(EntityId entity) const {
    const auto* data = component_manager_.get_component<UnitData>(entity);
    if (!data) return false;
    const auto prototype = get_unit_prototypes().find(static_cast<UnitType>(data->unit_type));
    return prototype != get_unit_prototypes().end() && prototype->second.construction_unit;
}

bool Simulation::structure_queued(FactionId faction, uint8_t structure_type) const {
    const auto line = production_manager_.production_lines().find(production_manager_.faction_line(faction));
    if (line == production_manager_.production_lines().end()) return false;
    auto queue = line->second.queue;
    for (; !queue.empty(); queue.pop()) {
        const auto& job = queue.front();
        if (job.type != ConstructionQueueEntry::Type::BUILDING) continue;
        if (job.structure_type == structure_type ||
            (job.structure_type == EARTHWORKS_JOB && job.graded_structure == structure_type)) return true;
    }
    return false;
}

size_t Simulation::issue_harvest_commands(const std::vector<EntityId>& ids, FactionId player, float x, float y) {
    return issue_commands(ids, player, CommandType::HARVEST, x, y);
}
size_t Simulation::issue_defend_commands(const std::vector<EntityId>& ids, FactionId player, float x, float y) {
    return issue_commands(ids, player, CommandType::DEFEND, x, y);
}
size_t Simulation::issue_install_commands(const std::vector<EntityId>& ids, FactionId player,
                                          float x, float y, InstallationType installation_type) {
    if (installation_type != InstallationType::FORWARD_OPERATING_BASE) return 0;
    return issue_commands(ids, player, CommandType::INSTALL, x, y,
                          static_cast<uint32_t>(installation_type));
}

size_t Simulation::issue_requisition_commands(const std::vector<EntityId>& ids, FactionId player,
                                             float x, float y, UnitType unit_type) {
    return issue_commands(ids, player, CommandType::REQUISITION, x, y, static_cast<uint32_t>(unit_type));
}

namespace {
constexpr uint32_t kVisionRefreshTicks = 5;
}

void Simulation::refresh_contact_grid() {
    contact_grid_.fill(0);
    for (const auto entity : component_manager_.entities_with<Position, Faction>(entity_manager_.get_entities())) {
        const auto* position = component_manager_.get_component<Position>(entity);
        const auto* faction = component_manager_.get_component<Faction>(entity);
        const auto* health = component_manager_.get_component<Health>(entity);
        if (health && health->is_dead) continue;
        constexpr int cell_metres = static_cast<int>(movement::kContactCellMeters);
        const int cell_x = static_cast<int>(motion::grid_cell(position->x, cell_metres) & (movement::kContactGridCells - 1));
        const int cell_y = static_cast<int>(motion::grid_cell(position->y, cell_metres) & (movement::kContactGridCells - 1));
        contact_grid_[cell_y * movement::kContactGridCells + cell_x] |= static_cast<uint8_t>(1u << static_cast<int>(faction->faction_id));
    }
}

bool Simulation::near_enemy(float x, float y, FactionId faction) const {
    constexpr int cell_metres = static_cast<int>(movement::kContactCellMeters);
    const int cell_x = static_cast<int>(motion::grid_cell(x, cell_metres));
    const int cell_y = static_cast<int>(motion::grid_cell(y, cell_metres));
    const uint8_t own = static_cast<uint8_t>(1u << static_cast<int>(faction));
    for (int row = cell_y - 2; row <= cell_y + 2; ++row) {
        for (int column = cell_x - 2; column <= cell_x + 2; ++column) {
            const int index = (row & (movement::kContactGridCells - 1)) * movement::kContactGridCells +
                (column & (movement::kContactGridCells - 1));
            if (contact_grid_[index] & ~own) return true;
        }
    }
    return false;
}

void Simulation::update_player_intelligence() {
    if (!intelligence_tracking_) return;
    for (const EntityId id : entity_manager_.get_entities()) {
        FactionId faction;
        if (get_unit_is_dead(id) || !get_unit_faction_id(id, faction) || faction == intelligence_observer_) continue;
        if (is_visible_to(intelligence_observer_, id)) {
            logistics_manager_.update_intelligence(id, get_unit_x(id), get_unit_y(id), tick_);
        } else if (logistics_manager_.get_intelligence(id) && logistics_manager_.get_intelligence(id)->currently_observed) {
            logistics_manager_.archive_intelligence(id);
        }
    }
}

void Simulation::refresh_vision_when_due() {
    if (vision_active_ && tick_ % kVisionRefreshTicks == 0) refresh_vision();
}

void Simulation::prediction_phase(float delta_ms) {
    const float dt = delta_ms / 1000.0f;
    if (tick_ % movement::kContactRefreshTicks == 1) refresh_contact_grid();
    const auto entities = component_manager_.entities_with<Position, Velocity>(entity_manager_.get_entities());
    // Each side's fuel store and each ground unit type's burn, looked up once a tick.
    std::array<Storage*, FACTION_COUNT> fuel_stores{};
    std::array<float, 256> burn_per_meter{};
    if (ground_fuel_burn_) {
        fuel_starved_.fill(0);
        for (size_t index = 0; index < FACTION_COUNT; ++index) {
            const auto store = production_manager_.storages().find(production_manager_.faction_storage(static_cast<FactionId>(index)));
            if (store != production_manager_.storages().end()) fuel_stores[index] = &store->second;
        }
        for (const auto& [type, prototype] : get_unit_prototypes()) {
            if (!prototype.is_aircraft && !prototype.is_naval) burn_per_meter[static_cast<uint8_t>(type)] = prototype.fuel_per_km / 1000.0f;
        }
    }

    for (auto entity_id : entities) {
        auto* pos = component_manager_.get_component<Position>(entity_id);
        auto* vel = component_manager_.get_component<Velocity>(entity_id);
        if (!pos || !vel) {
            continue;
        }

        auto* aircraft = component_manager_.get_component<Aircraft>(entity_id);
        auto* vessel = component_manager_.get_component<NavalVessel>(entity_id);
        // A VTOL flying home is moved by logistics_phase, which also sets its velocity.
        if (aircraft && aircraft->type == Aircraft::Type::VTOL &&
            aircraft->status == Aircraft::Status::RETURNING) continue;

        if ((aircraft && aircraft->status != Aircraft::Status::AIRBORNE) || (vessel && vessel->is_stranded)) {
            vel->x = vel->y = vel->z = 0;
            continue;
        }

        // Runway approaches own movement through rollout; generic point
        // steering must not move the plane a second time or stop it in mid-air.
        if (const auto ferry = orders_.ferry_flights.find(entity_id); ferry != orders_.ferry_flights.end() &&
            !ferry->second.leaving && !ferry->second.landed) continue;

        auto& navigation = navigation_for(entity_id);
        bool road_marching = false;
        const float heading_x = vel->x;
        const float heading_y = vel->y;
        auto target = orders_.move_targets.find(entity_id);
        if (target != orders_.move_targets.end()) {
            const Fixed dx = to_fixed(target->second.arrival.x) - to_fixed(pos->x);
            const Fixed dy = to_fixed(target->second.arrival.y) - to_fixed(pos->y);
            const Fixed distance = motion::length(dx, dy);
            const auto* data = component_manager_.get_component<UnitData>(entity_id);
            const Fixed base_move_speed = data ? to_fixed(data->speed) : Fixed::from_int(12);
            const Fixed road_multiplier = vessel || aircraft
                ? Fixed::one() : to_fixed(navigation.movement_speed_multiplier(pos->x, pos->y));
            const auto* off_road = component_manager_.get_component<OffRoadWear>(entity_id);
            const Fixed wear_speed_penalty = off_road
                ? mow::sim::min(get_off_road_settings().maximum_speed_penalty,
                    to_fixed(off_road->accumulated) * get_off_road_settings().speed_penalty_per_wear)
                : Fixed::zero();
            const auto* unit_faction = component_manager_.get_component<Faction>(entity_id);
            road_marching = !vessel && !aircraft && unit_faction &&
                distance > to_fixed(movement::kRoadMarchMinimumDistanceMeters) &&
                !near_enemy(pos->x, pos->y, unit_faction->faction_id);
            const Fixed move_speed = base_move_speed * road_multiplier * (Fixed::one() - wear_speed_penalty) *
                (road_marching ? to_fixed(movement::kRoadMarchSpeedMultiplier) : Fixed::one());
            const Fixed max_step = motion::per_tick(move_speed);

            const auto steer_toward = [&](Fixed desired_x, Fixed desired_y) {
                if (auto* steering = component_manager_.get_component<GroundSteering>(entity_id)) {
                    const auto zero = Fixed::zero();
                    const auto one = Fixed::one();
                    const Fixed sliver = Fixed::from_ratio(1, 1000);
                    const motion::Angle heading = to_angle(steering->heading);
                    // Headings run from +y toward +x, so the angle of (x, y) is atan2(x, y).
                    const motion::Angle forward = mow::sim::atan2(desired_x, desired_y);
                    const Fixed forward_error = mow::sim::abs(motion::radians_of(forward - heading));
                    const Fixed max_reverse = to_fixed(steering->max_reverse_speed);
                    const bool reverse = !steering->can_pivot_turn && max_reverse > zero &&
                        forward_error >= to_fixed(steering->reverse_preference_threshold);
                    const motion::Angle desired = reverse ? forward + motion::Angle::half() : forward;
                    steering->desired_heading = to_radians(desired);
                    const motion::Angle error = desired - heading;
                    const Fixed heading_error = motion::radians_of(error);
                    Fixed current_speed = to_fixed(steering->current_speed);
                    const Fixed speed_fraction = mow::sim::clamp(
                        mow::sim::abs(current_speed) / mow::sim::max(move_speed, sliver), zero, one);
                    const Fixed base_turn = to_fixed(steering->turn_rate);
                    const Fixed turn_rate = base_turn + (to_fixed(steering->turn_rate_at_speed) - base_turn) * speed_fraction;
                    const Fixed alignment = mow::sim::max(zero, mow::sim::cos(error));
                    const Fixed direction = reverse ? -one : one;
                    const Fixed maximum_speed = reverse ? max_reverse : move_speed;
                    // Wheeled vehicles retain a crawl speed through a sharp turn,
                    // causing an arc rather than a stationary center-axis spin.
                    const Fixed maneuver_speed = steering->can_pivot_turn ? zero : maximum_speed * Fixed::from_ratio(18, 100);
                    // Begin braking before the arrival radius. This keeps the
                    // kinematic vehicle from teleporting onto its final slot.
                    const Fixed stopping_speed = mow::sim::sqrt(mow::sim::max(
                        zero,
                        Fixed::from_int(2) * to_fixed(steering->deceleration) *
                            mow::sim::max(distance - to_fixed(movement::kArrivalRadiusMeters), zero)));
                    const Fixed travel_speed = mow::sim::min(maximum_speed * alignment, stopping_speed);
                    // The turn crawl is only needed while there is braking
                    // room. Cap it near the slot so it cannot create an
                    // endless low-speed orbit around the destination.
                    const Fixed turn_crawl_speed = mow::sim::min(maneuver_speed, stopping_speed);
                    Fixed chosen_speed = mow::sim::max(turn_crawl_speed, travel_speed);
                    // A vehicle that cannot pivot reaches a point at distance d
                    // and bearing error e only on a turn no wider than
                    // d / (2 sin e). Drive slowly enough that the turn it can
                    // make fits, or a fast chassis circles a nearby slot forever.
                    const Fixed bearing = mow::sim::abs(mow::sim::sin(error));
                    const Fixed minimum_radius = to_fixed(steering->minimum_turn_radius);
                    if (!steering->can_pivot_turn && bearing > Fixed::from_ratio(5, 100)) {
                        const Fixed fitting_radius = distance / (Fixed::from_int(2) * bearing);
                        Fixed fitting_speed;
                        if (fitting_radius >= minimum_radius) {
                            fitting_speed = to_fixed(steering->turn_rate_at_speed) * fitting_radius;
                        } else {
                            // Tighter than the chassis radius: only low-speed
                            // maneuver authority, which fades with speed, can do it.
                            const Fixed authority = to_fixed(steering->maneuver_turn_rate) * fitting_radius;
                            fitting_speed = authority / (one + authority / mow::sim::max(maximum_speed, sliver));
                        }
                        chosen_speed = mow::sim::min(chosen_speed, mow::sim::max(fitting_speed, Fixed::from_ratio(1, 10)));
                    }
                    const Fixed desired_speed = direction * chosen_speed;
                    const Fixed rate = to_fixed(desired_speed > current_speed ? steering->acceleration : steering->deceleration);
                    const Fixed speed_change = motion::per_tick(rate * to_fixed(steering->steering_response));
                    current_speed += mow::sim::clamp(desired_speed - current_speed, -speed_change, speed_change);
                    const Fixed radius_rate = mow::sim::abs(current_speed) / mow::sim::max(minimum_radius, sliver);
                    // At normal travel speeds the chassis follows its authored
                    // driving radius. A radius-only limit becomes pathological
                    // during the non-pivot turn crawl: yaw authority approaches
                    // zero precisely when the vehicle needs to recover its
                    // heading. Content can supply bounded low-speed maneuver
                    // authority; it fades out as the vehicle returns to driving
                    // speed and therefore cannot loosen normal-radius travel.
                    const Fixed low_speed_fraction = one - mow::sim::clamp(
                        mow::sim::abs(current_speed) / mow::sim::max(maximum_speed, sliver), zero, one);
                    const Fixed maneuver_rate = to_fixed(steering->maneuver_turn_rate) * low_speed_fraction;
                    const Fixed permitted_turn_rate = steering->can_pivot_turn
                        ? turn_rate : mow::sim::min(turn_rate, mow::sim::max(radius_rate, maneuver_rate));
                    const Fixed turn_step = motion::per_tick(permitted_turn_rate);
                    // Within one step of the wanted heading the turn finishes exactly on it.
                    const motion::Angle turned = mow::sim::abs(heading_error) <= turn_step
                        ? desired
                        : heading + motion::angle_of(heading_error < zero ? -turn_step : turn_step);
                    steering->heading = to_radians(turned);
                    steering->current_speed = to_coord(current_speed);
                    vel->x = to_coord(mow::sim::sin(turned) * current_speed);
                    vel->y = to_coord(mow::sim::cos(turned) * current_speed);
                } else {
                    vel->x = to_coord(desired_x * move_speed);
                    vel->y = to_coord(desired_y * move_speed);
                }
            };

            // Aircraft cannot brake: count a pass within one step as arrival so
            // they never jitter around a point they overshoot each tick.
            const Fixed arrival_radius = aircraft
                ? mow::sim::max(to_fixed(movement::kArrivalRadiusMeters), max_step)
                : to_fixed(movement::kArrivalRadiusMeters);
            if (distance <= arrival_radius) {
                complete_move(entity_id);
            } else {
                if (navigation.has_line_of_sight(
                        pos->x,
                        pos->y,
                        target->second.arrival.x,
                        target->second.arrival.y)) {
                    steer_toward(dx / distance, dy / distance);
                } else {
                    const auto direction = navigation.flow_direction(
                        pos->x,
                        pos->y,
                        target->second.strategic_route.x,
                        target->second.strategic_route.y
                    );
                    if (direction.first == 0 && direction.second == 0) {
                        vel->x = vel->y = 0;
                    } else {
                        steer_toward(to_fixed(direction.first), to_fixed(direction.second));
                    }
                }
            }
        }

        if (aircraft && orders_.move_targets.find(entity_id) == orders_.move_targets.end() && orbit_eligible(entity_id)) {
            const auto* data = component_manager_.get_component<UnitData>(entity_id);
            const Fixed speed = mow::sim::max(to_fixed(data ? data->speed : aircraft->cruise_speed), Fixed::one());
            auto orbit = orders_.air_orbits.find(entity_id);
            if (orbit == orders_.air_orbits.end()) {
                Fixed hx = to_fixed(heading_x), hy = to_fixed(heading_y);
                const Fixed pace = motion::length(hx, hy);
                if (pace < Fixed::from_ratio(1, 1000)) { hx = Fixed::one(); hy = Fixed::zero(); } else { hx /= pace; hy /= pace; }
                AirOrbit created;
                const Fixed radius = mow::sim::clamp(speed * Fixed::from_int(6), Fixed::from_int(400), Fixed::from_int(2500));
                created.radius = to_coord(radius);
                created.cx = to_coord(to_fixed(pos->x) - hy * radius);
                created.cy = to_coord(to_fixed(pos->y) + hx * radius);
                // The orbit's own angle is the mathematical one, from +x toward +y.
                created.angle = to_radians(mow::sim::atan2(to_fixed(pos->y) - to_fixed(created.cy),
                                                           to_fixed(pos->x) - to_fixed(created.cx)));
                orbit = orders_.air_orbits.emplace(entity_id, created).first;
            }
            auto& circle = orbit->second;
            const Fixed radius = to_fixed(circle.radius);
            const motion::Angle angle = to_angle(circle.angle) + motion::orbit_step(speed, radius);
            circle.angle = to_radians(angle);
            // The velocity that carries the plane to its next point on the circle in one tick.
            const Fixed per_second = Fixed::from_int(static_cast<int64_t>(mow::sim::kTicksPerSecond));
            vel->x = to_coord((to_fixed(circle.cx) + mow::sim::cos(angle) * radius - to_fixed(pos->x)) * per_second);
            vel->y = to_coord((to_fixed(circle.cy) + mow::sim::sin(angle) * radius - to_fixed(pos->y)) * per_second);
            vel->z = 0;
        }

        const Coord previous_x = pos->x;
        const Coord previous_y = pos->y;
        pos->x = to_coord(to_fixed(pos->x) + motion::per_tick(to_fixed(vel->x)));
        pos->y = to_coord(to_fixed(pos->y) + motion::per_tick(to_fixed(vel->y)));
        if (ground_fuel_burn_ && !aircraft && !vessel) {
            const auto driven = to_coord(motion::length(to_fixed(pos->x) - to_fixed(previous_x), to_fixed(pos->y) - to_fixed(previous_y)));
            const auto* data = component_manager_.get_component<UnitData>(entity_id);
            const auto* owner = component_manager_.get_component<Faction>(entity_id);
            const size_t side = owner ? static_cast<size_t>(owner->faction_id) : FACTION_COUNT;
            const auto need = data ? driven * burn_per_meter[data->unit_type] : 0;
            if (need > 0 && side < FACTION_COUNT && fuel_stores[side]) {
                auto& fuel = fuel_stores[side]->tactical.fuel;
                if (fuel.current >= need) {
                    fuel.current -= need;
                    fuel_stores[side]->energy_storage = fuel.current;
                } else {
                    // Out of fuel: the step is not taken.
                    pos->x = previous_x;
                    pos->y = previous_y;
                    vel->x = vel->y = 0;
                    if (auto* steering = component_manager_.get_component<GroundSteering>(entity_id)) steering->current_speed = 0;
                    ++fuel_starved_[side];
                }
            }
        }
        pos->z = to_coord(to_fixed(pos->z) + motion::per_tick(to_fixed(vel->z)));
        // Ground units follow the authoritative heightfield; aircraft and
        // vessels retain their own altitude/draft semantics.
        if (!aircraft && !vessel) {
            pos->z = terrain_.height_at(pos->x, pos->y);
        }
        if (auto* off_road = component_manager_.get_component<OffRoadWear>(entity_id)) {
            const auto distance_traveled = to_coord(motion::length(to_fixed(pos->x) - to_fixed(previous_x), to_fixed(pos->y) - to_fixed(previous_y)));
            if (distance_traveled > 0.0f) {
                const bool on_road = navigation.traversal_cost(
                    navigation.to_grid_x(pos->x), navigation.to_grid_y(pos->y)) < 0.99f;
                const auto& settings = get_off_road_settings();
                const float terrain_factor = on_road ? to_coord(settings.road_wear_multiplier) : 1.0f;
                const float unit_factor = off_road_unit_factor(off_road->unit_type);
                off_road->distance_traveled += distance_traveled;
                off_road->accumulated += distance_traveled * to_coord(settings.wear_per_meter) * terrain_factor *
                    (road_marching ? 1.0f / movement::kRoadMarchSpeedMultiplier : 1.0f) * unit_factor;
                if (auto* material = component_manager_.get_component<Material>(entity_id)) {
                    material->current = std::max(0.0f, material->current -
                        distance_traveled * to_coord(settings.material_per_meter) * terrain_factor * unit_factor);
                }
            }
        }
        if (auto* aircraft = component_manager_.get_component<Aircraft>(entity_id)) {
            aircraft->x = pos->x;
            aircraft->y = pos->y;
        }
        spatial_grid_.update(entity_id, pos->x, pos->y);
        if (vessel) { vessel->x = pos->x; vessel->y = pos->y; }
        if (component_manager_.get_component<Carrier>(entity_id)) {
            logistics_manager_.update_recovery_facility_position(entity_id, pos->x, pos->y);
        }
        auto patrol = orders_.patrol_orders.find(entity_id);
        if (patrol != orders_.patrol_orders.end() && orders_.move_targets.find(entity_id) == orders_.move_targets.end()) {
            patrol->second.returning = !patrol->second.returning;
            const auto target_position = patrol->second.returning ? patrol->second.origin : patrol->second.destination;
            move_unit(entity_id, target_position.x, target_position.y);
        }
    }
    separate_ground_units();
}

void Simulation::complete_move(EntityId entity) {
    if (auto* vel = component_manager_.get_component<Velocity>(entity)) {
        vel->x = 0.0f;
        vel->y = 0.0f;
    }
    if (auto* steering = component_manager_.get_component<GroundSteering>(entity)) {
        steering->current_speed = 0.0f;
        if (steering->yielding) {
            // Stepping aside is not where the unit was sent: its settled goal,
            // which crowded arrival looks at, stays what it was.
            steering->yielding = false;
            steering->yield_ticks_left = 0;
            steering->yield_cooldown = movement::kYieldCooldownTicks;
        } else if (const auto target = orders_.move_targets.find(entity); target != orders_.move_targets.end()) {
            steering->has_settled_goal = true;
            steering->settled_goal_x = target->second.arrival.x;
            steering->settled_goal_y = target->second.arrival.y;
        }
    }
    orders_.move_targets.erase(entity);
    // Drive the next queued leg. A waypoint that is no longer
    // walkable is skipped rather than ending the queue.
    if (auto queue = orders_.queued_moves.find(entity); queue != orders_.queued_moves.end()) {
        while (!queue->second.empty()) {
            const MoveTarget next = queue->second.front();
            queue->second.pop_front();
            if (assign_move_target(entity, next.arrival.x, next.arrival.y,
                                   next.strategic_route.x, next.strategic_route.y)) break;
        }
        if (queue->second.empty()) orders_.queued_moves.erase(queue);
    }
}

void Simulation::separate_ground_units() {
    // Ground vehicles only: aircraft and vessels have no GroundSteering.
    // Overlap is looked for in a per-tick hash grid sized to the largest hull.
    // A stopped unit that is overlapped drives to a free spot, and back once
    // its old spot is clear; hulls are only pushed apart when no spot is
    // clear, or for two moving units deeply overlapped. Pushes are computed
    // from the same positions and then applied in entity order, so the result
    // does not depend on the order pairs are visited and stays deterministic.
    // All the geometry is Fixed (S17); positions go back to the components at the end.
    struct Body {
        EntityId id;
        Position* pos;
        Fixed x, y;        // where it is at the start of this pass
        Fixed radius;
        const MoveTarget* target;
        GroundSteering* steering;
    };
    std::vector<Body> bodies;
    Fixed max_radius;
    for (const auto id : component_manager_.entities_with<Position, GroundSteering>(entity_manager_.get_entities())) {
        const auto* health = component_manager_.get_component<Health>(id);
        if (health && (health->is_dead || health->current <= 0)) continue;
        auto* pos = component_manager_.get_component<Position>(id);
        auto* steering = component_manager_.get_component<GroundSteering>(id);
        if (!pos || !steering || !is_finite(pos->x) || !is_finite(pos->y)) continue;
        const auto target = orders_.move_targets.find(id);
        // A yield ends when its move does: it arrived, was stopped, or timed out.
        if (steering->yield_cooldown > 0) --steering->yield_cooldown;
        if (steering->yield_retry > 0) --steering->yield_retry;
        if (steering->yielding) {
            if (target == orders_.move_targets.end()) {
                steering->yielding = false;
                steering->yield_ticks_left = 0;
                steering->yield_cooldown = movement::kYieldCooldownTicks;
            } else if (steering->yield_ticks_left == 0 || --steering->yield_ticks_left == 0) {
                complete_move(id);
                continue;
            }
        }
        bodies.push_back({id, pos, to_fixed(pos->x), to_fixed(pos->y), to_fixed(steering->footprint_radius),
                          target == orders_.move_targets.end() ? nullptr : &target->second, steering});
        max_radius = mow::sim::max(max_radius, bodies.back().radius);
    }
    if (bodies.size() < 2 || max_radius <= Fixed::zero()) return;

    const Fixed contact_slack = to_fixed(movement::kSeparationContactSlack);
    const Fixed cell = Fixed::from_int(2) * max_radius * contact_slack;
    const auto cell_of = [cell](Fixed v) {
        std::int64_t quotient = v.raw() / cell.raw();
        if (v.raw() % cell.raw() != 0 && v.raw() < 0) --quotient;
        return static_cast<int32_t>(quotient);
    };
    const auto key_of = [](int32_t cx, int32_t cy) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint32_t>(cy);
    };
    // (cell, body) pairs sorted by both, so each cell's bodies are one run in ascending order.
    using Entry = std::pair<uint64_t, uint32_t>;
    std::vector<Entry> buckets;
    buckets.reserve(bodies.size());
    for (uint32_t index = 0; index < bodies.size(); ++index) {
        buckets.emplace_back(key_of(cell_of(bodies[index].x), cell_of(bodies[index].y)), index);
    }
    std::sort(buckets.begin(), buckets.end());   // total-order: every (cell, body) pair is unique
    const auto bucket_of = [&buckets](uint64_t key) {
        const auto first = std::lower_bound(buckets.begin(), buckets.end(), Entry{key, 0});
        auto last = first;
        while (last != buckets.end() && last->first == key) ++last;
        return std::pair{first, last};
    };

    // Spots units are driving to, whether sent there or stepping aside, so a
    // unit making room does not park where another is about to stop. Kept in
    // the same kind of grid as the bodies and built only when a unit needs to
    // find a spot, which most ticks none does.
    struct Spot { Fixed x, y, radius; };
    std::map<uint64_t, std::vector<Spot>> reserved;
    bool reserved_built = false;
    const auto reserve = [&](Fixed x, Fixed y, Fixed radius) {
        reserved[key_of(cell_of(x), cell_of(y))].push_back({x, y, radius});
    };
    const auto ensure_reserved = [&]() {
        if (reserved_built) return;
        reserved_built = true;
        for (const auto& body : bodies) {
            if (body.target) reserve(to_fixed(body.target->arrival.x), to_fixed(body.target->arrival.y), body.radius);
        }
    };
    const auto walkable = [this](Fixed fx, Fixed fy) {
        const Coord x = to_coord(fx), y = to_coord(fy);
        return pathfinding_.is_walkable(pathfinding_.to_grid_x(x), pathfinding_.to_grid_y(y)) && is_land_position(x, y);
    };
    // Whether a hull of this radius fits at a point: no other hull, nor spot
    // someone is driving to, within `slack` times contact. Returning home asks
    // only for contact, so a spot where the unit stood touching a neighbour is
    // still its own.
    const auto clear_of_others = [&](uint32_t self, Fixed x, Fixed y, Fixed radius, Fixed slack) {
        ensure_reserved();
        const int32_t px = cell_of(x), py = cell_of(y);
        size_t examined = 0;
        for (int32_t ox = -1; ox <= 1; ++ox) {
            for (int32_t oy = -1; oy <= 1; ++oy) {
                const auto held = reserved.find(key_of(px + ox, py + oy));
                if (held != reserved.end()) {
                    for (const auto& spot : held->second) {
                        if (motion::closer_than(x - spot.x, y - spot.y, (radius + spot.radius) * slack)) return false;
                    }
                }
                const auto [first, last] = bucket_of(key_of(px + ox, py + oy));
                for (auto entry = first; entry != last; ++entry) {
                    const uint32_t k = entry->second;
                    // So crowded that the spot cannot be vouched for: not clear.
                    if (++examined > movement::kSeparationMaxNeighbors) return false;
                    if (k == self) continue;
                    const Body& other = bodies[k];
                    if (motion::closer_than(x - other.x, y - other.y, (radius + other.radius) * slack)) return false;
                }
            }
        }
        return true;
    };

    // Units that stepped aside drive back once their old spot is clear.
    for (uint32_t i = 0; i < bodies.size(); ++i) {
        Body& body = bodies[i];
        GroundSteering& gs = *body.steering;
        if (!gs.yield_home_valid) continue;
        if (body.target && !gs.yielding) {
            gs.yield_home_valid = false; // given another order meanwhile
            continue;
        }
        if (body.target || gs.yield_cooldown > 0) continue; // still driving, or just finished
        const Fixed hx = to_fixed(gs.yield_home_x), hy = to_fixed(gs.yield_home_y);
        if (motion::within(body.x - hx, body.y - hy, to_fixed(movement::kYieldHomeArrivalMeters))) {
            gs.yield_home_valid = false;
            continue;
        }
        if (gs.yield_home_wait == 0 || --gs.yield_home_wait == 0) {
            gs.yield_home_valid = false;
            continue;
        }
        const Fixed two = Fixed::from_int(2);
        if (!walkable(hx, hy) || !walkable((hx + body.x) / two, (hy + body.y) / two) ||
            !clear_of_others(i, hx, hy, body.radius, Fixed::one())) continue;
        if (assign_move_target(body.id, gs.yield_home_x, gs.yield_home_y, gs.yield_home_x, gs.yield_home_y)) {
            gs.yielding = true;
            gs.yield_ticks_left = movement::kYieldMaxTicks;
            body.target = &orders_.move_targets.find(body.id)->second;
            reserve(hx, hy, body.radius);
        }
    }

    std::vector<Fixed> push_x(bodies.size()), push_y(bodies.size());
    std::vector<uint8_t> arrived(bodies.size(), 0);
    // A neighbour that overlaps a stopped unit enough to ask it to make room.
    struct YieldRequest {
        uint32_t yielder;
        uint32_t other;
        Fixed away_x, away_y; // unit vector from the other unit towards the yielder
        Fixed overlap;        // contact - distance
        bool other_moving;    // a passer-by, so the yielder's own spot is worth returning to
    };
    // The strongest overlap each stopped unit has been asked to make room for.
    // One per unit: a crowd has thousands of overlapping pairs and a unit only
    // needs one reason to move.
    std::vector<YieldRequest> request_of(bodies.size());
    std::vector<uint8_t> has_request(bodies.size(), 0);
    std::vector<uint32_t> requested;
    const auto record_request = [&](const YieldRequest& request) {
        if (!has_request[request.yielder]) {
            has_request[request.yielder] = 1;
            requested.push_back(request.yielder);
            request_of[request.yielder] = request;
            return;
        }
        auto& held = request_of[request.yielder];
        if (request.overlap > held.overlap || (request.overlap == held.overlap && request.other < held.other)) held = request;
    };
    const auto occupies_destination = [](const Body& mover, const Body& other, Fixed contact) {
        if (!mover.target || mover.steering->yielding) return false;
        const Fixed tx = to_fixed(mover.target->arrival.x), ty = to_fixed(mover.target->arrival.y);
        // A unit sitting on the destination that is stopped, or is bound for
        // the same spot. A unit only driving through it does not count.
        const Fixed on_spot = contact * to_fixed(movement::kSeparationOnSpotFraction);
        if (motion::closer_than(other.x - tx, other.y - ty, on_spot) &&
            (!other.target ||
             motion::closer_than(to_fixed(other.target->arrival.x) - tx, to_fixed(other.target->arrival.y) - ty, on_spot))) return true;
        // A stopped unit that was sent to the same spot: the crowd around
        // that spot has reached it, so join the crowd's edge.
        if (other.target || !other.steering->has_settled_goal) return false;
        if (!motion::closer_than(to_fixed(other.steering->settled_goal_x) - tx,
                                 to_fixed(other.steering->settled_goal_y) - ty, on_spot)) return false;
        return motion::within(mover.x - tx, mover.y - ty, to_fixed(movement::kCrowdedArrivalMeters));
    };
    const auto can_yield = [](const Body& body) {
        return !body.target && !body.steering->yielding && body.steering->yield_cooldown == 0 &&
               body.steering->yield_retry == 0;
    };
    const Fixed yield_overlap = to_fixed(movement::kYieldOverlapFraction);
    const Fixed deep = to_fixed(movement::kSeparationDeepFraction);
    const Fixed mover_share = to_fixed(movement::kSeparationMoverShare);
    const Fixed resolve = to_fixed(movement::kSeparationResolveFraction);
    const Fixed half = Fixed::from_ratio(1, 2);
    for (uint32_t i = 0; i < bodies.size(); ++i) {
        const Body& a = bodies[i];
        const int32_t cx = cell_of(a.x), cy = cell_of(a.y);
        size_t examined = 0;
        for (int32_t ox = -1; ox <= 1 && examined < movement::kSeparationMaxNeighbors; ++ox) {
            for (int32_t oy = -1; oy <= 1 && examined < movement::kSeparationMaxNeighbors; ++oy) {
                const auto [begin, last] = bucket_of(key_of(cx + ox, cy + oy));
                // Bodies in a cell are in ascending order. Skip earlier pairs
                // without repeatedly scanning a crowded cell.
                const auto first = std::upper_bound(begin, last, Entry{key_of(cx + ox, cy + oy), i});
                for (auto entry = first; entry != last && examined < movement::kSeparationMaxNeighbors; ++entry) {
                    ++examined;
                    const uint32_t j = entry->second;
                    const Body& b = bodies[j];
                    const Fixed dx = b.x - a.x;
                    const Fixed dy = b.y - a.y;
                    const Fixed contact = a.radius + b.radius;
                    if (!motion::closer_than(dx, dy, contact * contact_slack)) continue;
                    if (occupies_destination(a, b, contact)) arrived[i] = 1;
                    if (occupies_destination(b, a, contact)) arrived[j] = 1;
                    if (!motion::closer_than(dx, dy, contact)) continue;
                    Fixed nx, ny;
                    const Fixed d = motion::length(dx, dy);
                    if (d < Fixed::from_ratio(1, 1000)) {
                        // Exactly stacked: split along a direction fixed by the pair's ids.
                        const uint32_t h = (a.id * 2654435761u) ^ (b.id * 40503u + 0x9e3779b9u);
                        const motion::Angle angle = motion::Angle::from_turn_fraction(h % 3600u, 3600u);
                        nx = mow::sim::cos(angle);
                        ny = mow::sim::sin(angle);
                    } else {
                        nx = dx / d;
                        ny = dy / d;
                    }
                    // nx, ny point from a towards b. A unit already driving clear
                    // of the overlap needs nothing more from its neighbour.
                    if (a.steering->yielding || b.steering->yielding) continue;
                    if (d < contact * yield_overlap) {
                        // The stopped one gives way to a mover; of two stopped
                        // units, the higher id.
                        int yielder = -1;
                        if (can_yield(a) && can_yield(b)) yielder = a.id > b.id ? 0 : 1;
                        else if (can_yield(a) && b.target) yielder = 0;
                        else if (can_yield(b) && a.target) yielder = 1;
                        else if (can_yield(a) && !b.target) yielder = 0;
                        else if (can_yield(b) && !a.target) yielder = 1;
                        if (yielder >= 0) {
                            record_request(yielder == 0
                                ? YieldRequest{i, j, -nx, -ny, contact - d, b.target != nullptr}
                                : YieldRequest{j, i, nx, ny, contact - d, a.target != nullptr});
                            continue;
                        }
                        // Nobody can drive clear. A unit whose search just found
                        // no free spot is forced apart for now; one that is
                        // only waiting out a cooldown is left alone.
                        if (a.steering->yield_retry == 0 && b.steering->yield_retry == 0) continue;
                    } else if (a.steering->yield_retry == 0 && b.steering->yield_retry == 0 &&
                               d >= contact * deep) {
                        continue;
                    }
                    // Hulls are only forced apart for two units that cannot
                    // drive clear of each other and are deeply overlapped.
                    const Fixed share_a = (a.target && !b.target) ? mover_share
                        : (!a.target && b.target) ? Fixed::one() - mover_share : half;
                    const Fixed push = (contact - d) * resolve;
                    push_x[i] -= nx * push * share_a;
                    push_y[i] -= ny * push * share_a;
                    push_x[j] += nx * push * (Fixed::one() - share_a);
                    push_y[j] += ny * push * (Fixed::one() - share_a);
                }
            }
        }
    }

    // Stopped units that were overlapped drive to a free spot, lowest unit
    // first, up to kYieldMaxPerTick of them a tick.
    if (!requested.empty()) {
        std::sort(requested.begin(), requested.end());   // total-order: one request per body
        size_t started = 0;
        for (const uint32_t yielder : requested) {
            if (started >= movement::kYieldMaxPerTick) break;
            const YieldRequest& request = request_of[yielder];
            Body& mover = bodies[yielder];
            const Body& other = bodies[request.other];
            if (!can_yield(mover)) continue;
            const motion::Angle facing = to_angle(mover.steering->heading);
            const Fixed forward_x = mow::sim::sin(facing), forward_y = mow::sim::cos(facing);
            const bool can_reverse = !mover.steering->can_pivot_turn && mover.steering->max_reverse_speed > 0;
            const Fixed reverse_cosine = mow::sim::cos(to_angle(mover.steering->reverse_preference_threshold));
            bool found = false;
            Fixed best_cost = Fixed::max(), best_x, best_y;
            const Fixed touch = (mover.radius + other.radius) * contact_slack + to_fixed(movement::kYieldMarginMeters);
            for (int ring = 0; ring < movement::kYieldRings && !found; ++ring) {
                const Fixed reach = touch + Fixed::from_int(ring) * mover.radius;
                // The directions candidate spots are tried in, rotated from the way
                // the neighbour pushes the unit.
                for (int step = 0; step < movement::kYieldDirections; ++step) {
                    const motion::Angle turn = motion::Angle::from_turn_fraction(
                        static_cast<uint32_t>(step), static_cast<uint32_t>(movement::kYieldDirections));
                    const Fixed turn_cos = mow::sim::cos(turn), turn_sin = mow::sim::sin(turn);
                    const Fixed ux = request.away_x * turn_cos - request.away_y * turn_sin;
                    const Fixed uy = request.away_x * turn_sin + request.away_y * turn_cos;
                    const Fixed x = other.x + ux * reach;
                    const Fixed y = other.y + uy * reach;
                    const Fixed dx = x - mover.x, dy = y - mover.y;
                    const Fixed travel = motion::length(dx, dy);
                    if (travel < half) continue;
                    const Fixed aligned = (dx * forward_x + dy * forward_y) / travel; // 1 ahead, -1 behind
                    Fixed cost = travel + (Fixed::one() - aligned) * to_fixed(movement::kYieldTurnPenaltyMeters);
                    if (can_reverse && aligned <= reverse_cosine) cost += to_fixed(movement::kYieldReversePenaltyMeters);
                    if (cost >= best_cost) continue;
                    if (!walkable(x, y) || !walkable((x + mover.x) / Fixed::from_int(2), (y + mover.y) / Fixed::from_int(2))) continue;
                    if (!clear_of_others(yielder, x, y, mover.radius, contact_slack)) continue;
                    best_cost = cost;
                    best_x = x;
                    best_y = y;
                    found = true;
                }
            }
            if (found) {
                const Coord to_x = to_coord(best_x), to_y = to_coord(best_y);
                if (assign_move_target(mover.id, to_x, to_y, to_x, to_y)) {
                    GroundSteering& gs = *mover.steering;
                    // Home is the spot the unit was sent to when it is standing
                    // on it, so a unit shouldered aside several times does not
                    // drift by its stopping tolerance each time.
                    const bool on_goal = gs.has_settled_goal &&
                        motion::within(to_fixed(gs.settled_goal_x) - mover.x, to_fixed(gs.settled_goal_y) - mover.y,
                                       to_fixed(movement::kYieldGoalSnapMeters));
                    const Coord home_x = on_goal ? gs.settled_goal_x : mover.pos->x;
                    const Coord home_y = on_goal ? gs.settled_goal_y : mover.pos->y;
                    gs.yielding = true;
                    gs.yield_ticks_left = movement::kYieldMaxTicks;
                    // Only worth returning to if what overlapped it was passing
                    // by: a unit that was stopped on top of another has no
                    // spot of its own to go back to.
                    if (!gs.yield_home_valid && request.other_moving) {
                        gs.yield_home_valid = true;
                        gs.yield_home_x = home_x;
                        gs.yield_home_y = home_y;
                        gs.yield_home_wait = movement::kYieldReturnWaitTicks;
                    }
                    mover.target = &orders_.move_targets.find(mover.id)->second;
                    reserve(best_x, best_y, mover.radius);
                    ++started;
                }
            } else {
                // Nowhere clear to drive (a packed crowd): force this pair of
                // hulls apart now, and for the next few ticks, as a last resort.
                mover.steering->yield_retry = movement::kYieldRetryTicks;
                const Fixed push = request.overlap * resolve * half;
                push_x[yielder] += request.away_x * push;
                push_y[yielder] += request.away_y * push;
                push_x[request.other] -= request.away_x * push;
                push_y[request.other] -= request.away_y * push;
            }
        }
    }

    const Fixed max_push = to_fixed(movement::kSeparationMaxPushMeters);
    for (uint32_t i = 0; i < bodies.size(); ++i) {
        const Body& body = bodies[i];
        if (arrived[i] && body.target) complete_move(body.id);
        Fixed px = push_x[i], py = push_y[i];
        const Fixed size = motion::length(px, py);
        if (size == Fixed::zero()) continue;
        if (size > max_push) {
            px = px * max_push / size;
            py = py * max_push / size;
        }
        // Never push a unit from open ground into a blocked or water cell;
        // slide along the obstacle when one axis is still open.
        const auto open = [this](Coord x, Coord y) {
            return pathfinding_.is_walkable(pathfinding_.to_grid_x(x), pathfinding_.to_grid_y(y));
        };
        const Coord x = body.pos->x, y = body.pos->y;
        const Coord pushed_x = to_coord(to_fixed(x) + px), pushed_y = to_coord(to_fixed(y) + py);
        Coord nx = pushed_x, ny = pushed_y;
        if (open(x, y) && !open(nx, ny)) {
            if (open(pushed_x, y)) ny = y;
            else if (open(x, pushed_y)) nx = x;
            else continue;
        }
        body.pos->x = nx;
        body.pos->y = ny;
        body.pos->z = terrain_.height_at(nx, ny);
        spatial_grid_.update(body.id, nx, ny);
    }
}

void Simulation::record_combat_event(CombatEventKind kind, EntityId entity, float vx, float vy) {
    const auto* position = component_manager_.get_component<Position>(entity);
    const auto* owner = component_manager_.get_component<Faction>(entity);
    const auto* data = component_manager_.get_component<UnitData>(entity);
    if (!position || !owner) return;
    uint8_t audience = 0;
    std::array<uint64_t, 3> sequences{};
    for (size_t index = 0; index < FACTION_COUNT; ++index) {
        const auto viewer = static_cast<FactionId>(index);
        // The owner always receives its own event. Avoid a visibility lookup
        // for that side, especially in unconfigured benchmark matches where
        // the fallback sight test scans live sensors.
        if (owner->faction_id == viewer ||
            (vision_active_ ? is_watched(viewer, entity, position->x, position->y)
                            : is_position_visible_to(viewer, position->x, position->y))) {
            audience |= uint8_t(1u << index);
            sequences[index] = ++combat_event_viewer_sequences_[index];
        }
    }
    if (combat_events_.size() == MAX_COMBAT_EVENTS) combat_events_.pop_front();
    combat_events_.push_back({++combat_event_sequence_, tick_, kind, entity,
        data ? data->unit_type : -1, static_cast<int>(owner->faction_id),
        position->x, position->y, vx, vy, is_airborne(entity), audience, sequences});
}

std::vector<CombatPresentationEvent> Simulation::combat_events_after(uint64_t cursor, FactionId viewer) const {
    std::vector<CombatPresentationEvent> result;
    const auto faction = static_cast<unsigned>(viewer);
    if (faction >= FACTION_COUNT) return result;
    for (const auto& event : combat_events_) {
        if (event.viewer_sequences[faction] > cursor && (event.audience & (1u << faction))) {
            auto visible = event;
            visible.sequence = event.viewer_sequences[faction];
            result.push_back(visible);
        }
    }
    return result;
}

void Simulation::record_radio_event(RadioEventKind kind, FactionId listener, float x, float y,
                                    int count, EntityId subject) {
    const auto index = static_cast<size_t>(listener);
    if (index >= FACTION_COUNT) return;
    RadioEvent event{++radio_event_sequences_[index], tick_, kind, listener, x, y};
    for (const EntityId post : {match_player_post_, match_enemy_post_}) {
        const auto* owner = component_manager_.get_component<Faction>(post);
        const auto* position = component_manager_.get_component<Position>(post);
        if (!owner || !position || owner->faction_id != listener) continue;
        event.has_reference = true;
        event.reference_x = position->x;
        event.reference_y = position->y;
    }
    event.count = count;
    event.subject = subject;
    auto& events = radio_events_[index];
    if (events.size() == MAX_RADIO_EVENTS) events.pop_front();
    events.push_back(event);
}

std::vector<RadioEvent> Simulation::radio_events_after(uint64_t cursor, FactionId listener) const {
    std::vector<RadioEvent> result;
    const auto index = static_cast<size_t>(listener);
    if (index >= FACTION_COUNT) return result;
    for (const auto& event : radio_events_[index]) {
        if (event.sequence > cursor) result.push_back(event);
    }
    return result;
}

// Runs on the vision refresh, over aircraft only. A side is told once when
// hostile aircraft enter its own sight, however many there are.
void Simulation::update_air_threat_reports() {
    std::array<int, FACTION_COUNT> counts{};
    std::array<float, FACTION_COUNT> sum_x{}, sum_y{};
    for (const auto entity : component_manager_.entities_with<Aircraft, Position, Faction>(entity_manager_.get_entities())) {
        if (!is_airborne(entity) || get_unit_is_dead(entity)) continue;
        const auto* position = component_manager_.get_component<Position>(entity);
        const auto owner = component_manager_.get_component<Faction>(entity)->faction_id;
        for (size_t side = 0; side < FACTION_COUNT; ++side) {
            const auto viewer = static_cast<FactionId>(side);
            if (viewer == owner || !vision_map_.visible_in_sky(viewer, position->x, position->y)) continue;
            ++counts[side];
            sum_x[side] += position->x;
            sum_y[side] += position->y;
        }
    }
    for (size_t side = 0; side < FACTION_COUNT; ++side) {
        auto& threat = air_threats_[side];
        if (counts[side] > 0) {
            if (!threat.active) {
                record_radio_event(RadioEventKind::AIR_HOSTILE_INBOUND, static_cast<FactionId>(side),
                                   sum_x[side] / counts[side], sum_y[side] / counts[side], counts[side]);
            }
            threat.active = true;
            threat.last_seen_tick = tick_;
        } else if (threat.active && tick_ - threat.last_seen_tick >= kAirThreatClearTicks) {
            threat.active = false;
        }
    }
}

void Simulation::combat_phase(float delta_ms) {
    if (!vision_active_) {
        for (auto& observers : combat_observers_) observers.clear();
        for (const auto id : entity_manager_.get_entities()) {
            const auto* owner = component_manager_.get_component<Faction>(id);
            const auto* health = component_manager_.get_component<Health>(id);
            const auto* sensor = component_manager_.get_component<UnitData>(id);
            const auto* weapon = component_manager_.get_component<Weapon>(id);
            const auto* position = component_manager_.get_component<Position>(id);
            if (!owner || !health || health->is_dead || health->current <= 0 || !position ||
                (!sensor && !weapon)) continue;
            const size_t index = static_cast<size_t>(owner->faction_id);
            if (index < combat_observers_.size()) combat_observers_[index].push_back(id);
        }
        combat_observers_active_ = true;
    }
    combat_manager_.update(delta_ms, spatial_grid_, component_manager_);
    combat_observers_active_ = false;
    const auto entities = entity_manager_.get_entities();
    for (auto id : entities) {
        const auto* health = component_manager_.get_component<Health>(id);
        if (health && (health->is_dead || health->current <= 0)) destroy_unit(id);
    }
}

void Simulation::logistics_phase(float delta_ms) {
    const auto aircraft = component_manager_.entities_with<Aircraft>(entity_manager_.get_entities());
    // Return orders transfer motion to recovery guidance until touchdown.
    for (auto id : aircraft) {
        auto* plane=component_manager_.get_component<Aircraft>(id);
        if (!plane || plane->status != Aircraft::Status::RETURNING) continue;
        if (plane->type == Aircraft::Type::VTOL) {
            // Chosen again each tick, so a lost airfield or a full carrier deck sends it on.
            VtolRecoveryPoint point;
            if (vtol_recovery_point(id, point)) fly_vtol_home(id, point);
            else abandon_vtol_return(id);   // nowhere left to go: it holds where it is
            continue;
        }
        const auto* facility=component_manager_.get_component<RecoveryFacility>(plane->target_base);
        if (!facility || get_unit_is_dead(plane->target_base)) continue;
        const float dx=facility->x-plane->x, dy=facility->y-plane->y;
        const auto distance=motion::distance_between(plane->x,plane->y,facility->x,facility->y);
        const auto step=std::min(distance,plane->cruise_speed*delta_ms/1000.0f);
        if (distance>0 && step>0) { plane->x+=dx/distance*step; plane->y+=dy/distance*step; }
        logistics_manager_.queue_aircraft_for_landing(id,plane->target_base);
    }
    logistics_manager_.update_all(delta_ms);
    logistics_manager_.batch_safe_return_check(aircraft, pathfinding_);
    for (auto id : aircraft) {
        auto* plane = component_manager_.get_component<Aircraft>(id);
        auto* position = component_manager_.get_component<Position>(id);
        if (plane && position && plane->status != Aircraft::Status::AIRBORNE) {
            position->x = plane->x; position->y = plane->y;
            spatial_grid_.update(id, position->x, position->y);
        }
    }

    std::vector<EntityId> crashed;
    for (EntityId entity_id : aircraft) {
        auto* aircraft_component = component_manager_.get_component<Aircraft>(entity_id);
        if (aircraft_component && aircraft_component->status == Aircraft::Status::CRASHED) {
            crashed.push_back(entity_id);
        }
    }
    for (EntityId entity_id : crashed) {
        destroy_unit(entity_id);
    }
}

void Simulation::economy_phase(float delta_ms) {
     refresh_unit_counts();
     for (size_t index = 0; index < FACTION_COUNT; ++index) {
         const auto faction = static_cast<FactionId>(index);
         // An inbound delivery was paid for, so production must leave it a slot.
         const int reserved = (reinforcement_delivery_.state() == ReinforcementDeliveryState::INCOMING &&
             reinforcement_delivery_.owner() == faction ? 1 : 0) + inbound_unit_count(faction);
         production_manager_.set_unit_slots(faction, unit_cap_per_player_ - unit_counts_[index] - reserved);
     }
     production_manager_.update_all(delta_ms);
     requisition_manager_.update(delta_ms, production_manager_, *this);
     update_harvesters(delta_ms);
    
    // Spawn units for completed constructions
    auto& completed = production_manager_.get_completed_constructions();
    for (size_t index = 0; index < completed.size(); ++index) {
        const auto& comp = completed[index];
        if (comp.is_structure && comp.structure_type == EARTHWORKS_JOB) {
            for (const auto& claim : site_claims_) {
                if (claim.x == comp.x && claim.y == comp.y) {
                    terrain_.flatten_rect(claim.x, claim.y, claim.half_x, claim.half_y, claim.pad_height);
                    break;
                }
            }
            continue;
        }
        if (comp.is_structure) {
			// Block the same footprint placement claimed, then move out any ground
			// unit standing on it: pathfinding cannot start from a blocked cell.
			const StructureSiteRules rules = structure_site_rules(comp.structure_type);
			const float half_width = rules.footprint_x > 0.0f ? rules.footprint_x * 0.5f : 30.0f;
			const float half_height = rules.footprint_y > 0.0f ? rules.footprint_y * 0.5f : 30.0f;
			pathfinding_.block_world_rectangle(comp.x, comp.y, half_width, half_height);
			evict_ground_units(comp.x, comp.y, half_width, half_height);
			vision_sources_.push_back({comp.faction_id, comp.x, comp.y, structure_view_range(comp.structure_type), structure_eye_height(comp.structure_type)});
			if (power_grid_.active())
				power_grid_.add_structure_demand(static_cast<int>(comp.faction_id), structure_power_demand(comp.structure_type));
            if (comp.structure_type == 2)
                territorial_control_.add_installation(comp.x, comp.y, InstallationType::AIRFIELD, comp.faction_id);
            continue;
        }
        // Factories report their storage position, but a unit spawned at that
        // exact point would be hidden inside the commander model.  Use a
        // deterministic rally line so completed units are immediately visible
        // and remain separated when several jobs finish on one tick.
        const auto proto = get_unit_prototypes().find(comp.unit_type);
        const bool arriving_aircraft = proto != get_unit_prototypes().end() && proto->second.is_aircraft && proto->second.requires_runway;
        const bool naval_unit = proto != get_unit_prototypes().end() && proto->second.is_naval;
        float spawn_x = comp.x;
        float spawn_y = comp.y;
        if (theater_water_rules_enabled_ && !arriving_aircraft && !naval_unit && !is_land_position(spawn_x, spawn_y)) {
            const auto line_id = production_manager_.faction_line(comp.faction_id);
            const auto line_it = production_manager_.production_lines().find(line_id);
            if (line_it != production_manager_.production_lines().end()) {
                const auto storage_it = production_manager_.storages().find(line_it->second.storage_id);
                if (storage_it != production_manager_.storages().end()) {
                    spawn_x = storage_it->second.x;
                    spawn_y = storage_it->second.y;
                }
            }
        }
        const float rally_x = arriving_aircraft ? pathfinding_.min_world_x_center() - pathfinding_.cell_size() : naval_unit ? spawn_x : spawn_x + 5.0f + static_cast<float>(index) * 3.0f;
        // Arriving winged aircraft enter well north/south of their runway,
        // already flying east. Recon flights retain their existing ingress.
        const bool runway_ferry = arriving_aircraft && proto->second.recon_loiter_seconds <= 0.0f;
        if (runway_ferry) {
            float ax = comp.x, ay = comp.y;
            if (territorial_control_.get_active_installation_position(comp.faction_id, InstallationType::AIRFIELD, ax, ay))
                spawn_y = ay + (ay >= 0.0f ? 4500.0f : -4500.0f);
        }
        const auto spawned_id = create_unit_with_type(rally_x, spawn_y, comp.unit_type, comp.faction_id);
        if (arriving_aircraft && spawned_id >= 0) {
            // This aircraft was manufactured at an external strategic airfield
            // and paid an operational ferry cost. It therefore enters the
            // tactical simulation already airborne; routing it through a local
            // takeoff queue strands it beyond the map boundary it must cross.
            if (auto* aircraft = component_manager_.get_component<Aircraft>(static_cast<EntityId>(spawned_id))) {
                aircraft->status = Aircraft::Status::AIRBORNE;
                aircraft->mission = Aircraft::Mission::PATROL;
                if (proto->second.recon_loiter_seconds > 0.0f) {
                    // The flight plan covers the whole trip, so there is no base
                    // to return to and no airborne limit to crash against.
                    aircraft->mission = Aircraft::Mission::RECON;
                    aircraft->max_airborne_time_ms = 0.0f;
                    aircraft->fuel_consumption_rate = 0.0f;
                    aircraft->material_consumption_rate = 0.0f;
                }
            }
            const bool flight_plan = proto->second.recon_loiter_seconds > 0.0f;
            float destination_x = flight_plan ? std::clamp(comp.x, pathfinding_.min_world_x_center(), pathfinding_.max_world_x_center()) : comp.x;
            float destination_y = flight_plan ? std::clamp(comp.y, pathfinding_.min_world_y_center(), pathfinding_.max_world_y_center()) : comp.y;
            if (!flight_plan) {
                // A ferried aircraft flies to its own airfield and lands there.
                territorial_control_.get_active_installation_position(comp.faction_id, InstallationType::AIRFIELD, destination_x, destination_y);
                auto& flight = orders_.ferry_flights[static_cast<EntityId>(spawned_id)];
                flight = {};
                flight.airfield_x = destination_x;
                flight.airfield_y = destination_y;
                flight.approach.emplace(rally_x, spawn_y, std::numbers::pi_v<float>*0.5f,
                                        destination_x, destination_y, proto->second.speed);
            }
            if (flight_plan) {
                orders_.recon_flights[static_cast<EntityId>(spawned_id)] = {destination_x, destination_y, proto->second.recon_loiter_seconds * 1000.0f};
            }
            move_unit(static_cast<EntityId>(spawned_id), destination_x, destination_y);
        }
    }
    production_manager_.clear_completed_constructions();
    deliver_inbound_forces();
}

void Simulation::update_harvesters(float delta_ms) {
    auto harvesters = component_manager_.entities_with<Harvester>(entity_manager_.get_entities());
    
    for (auto entity_id : harvesters) {
        auto* harvester = component_manager_.get_component<Harvester>(entity_id);
        if (!harvester) continue;
        
        production_manager_.extract_resource(harvester->node_id, delta_ms);
    }
}

void Simulation::update_roads(float delta_ms) {
    for (const auto& completed_road : road_network_.update(delta_ms)) {
        apply_completed_road(completed_road);
    }
}

void Simulation::update_control_points(float delta_ms) {
    if (control_point_battle_.active()) {
        std::vector<ControlPointUnitPresence> unit_presence;
        const auto entities = component_manager_.entities_with<Position, Faction, GroundSteering>(entity_manager_.get_entities());
        unit_presence.reserve(entities.size());
        for (const auto entity : entities) {
            const auto* position = component_manager_.get_component<Position>(entity);
            const auto* faction = component_manager_.get_component<Faction>(entity);
            const auto* health = component_manager_.get_component<Health>(entity);
            if (position && faction && (!health || !health->is_dead)) {
                unit_presence.push_back({faction->faction_id, position->x, position->y});
            }
        }
        control_point_battle_.update(delta_ms, unit_presence);
    }
}

void Simulation::update_reinforcements(float delta_ms) {
    // The delivery opens by itself when its side has a completed airfield. Until then each tick
    // leaves it saying an airfield is required. Once it is open it is left alone, since
    // configuring it again would cancel a delivery under way.
    if (delivery_rule_.enabled) {
        const ReinforcementDeliveryState state = reinforcement_delivery_.state();
        if (state == ReinforcementDeliveryState::INACTIVE || state == ReinforcementDeliveryState::REJECTED) {
            configure_reinforcement_delivery(0, 0, delivery_rule_.radius,
                                             static_cast<FactionId>(delivery_rule_.faction));
        }
    }
    if (reinforcement_delivery_.update(delta_ms)) {
        const auto& package = reinforcement_delivery_.package();
        // Aircraft land at the selected airfield. Ground cargo deploys at a
        // deterministic egress point just beyond its runway footprint.
        float deploy_x = reinforcement_delivery_.selected_x();
        float deploy_y = reinforcement_delivery_.selected_y() + 1000.0f;
        if (!pathfinding_.is_walkable(pathfinding_.to_grid_x(deploy_x), pathfinding_.to_grid_y(deploy_y))) {
            deploy_y = reinforcement_delivery_.selected_y() - 1000.0f;
        }
        create_unit_with_type(deploy_x, deploy_y, package.unit_type, reinforcement_delivery_.owner());
    }
}

void Simulation::begin_match(EntityId player_post, EntityId enemy_post) {
    match_player_post_ = player_post;
    match_enemy_post_ = enemy_post;
    match_result_ = -1;
    match_victory_reason_ = 0;
    key_site_victory_sites_.clear();
    key_sites_required_ = 0;
    key_site_hold_ticks_required_ = 0;
    key_sites_held_.fill(0);
    key_site_hold_ticks_.fill(0);
    if (const auto* owner = component_manager_.get_component<Faction>(player_post)) match_player_faction_ = owner->faction_id;
    if (const auto* owner = component_manager_.get_component<Faction>(enemy_post)) match_enemy_faction_ = owner->faction_id;
    match_start_tick_ = tick_;
    match_record_.begin(tick_, command_position_scale_);
    match_record_.set_info("ai_doctrine", ai_manager_->doctrine().key);
    match_record_.set_info("ai_difficulty", ai_manager_->difficulty().key);
    match_record_.set_info("player_post", std::to_string(player_post));
    match_record_.set_info("enemy_post", std::to_string(enemy_post));
    for (const EntityId post : {player_post, enemy_post}) {
        const auto* position = component_manager_.get_component<Position>(post);
        const auto* faction = component_manager_.get_component<Faction>(post);
        if (position && faction) vision_sources_.push_back({faction->faction_id, position->x, position->y, kCommandPostViewRange, kCommandPostEyeHeight});
    }
    vision_map_.configure(world_width_ > 0.0f ? world_width_ : 40000.0f, world_height_ > 0.0f ? world_height_ : 40000.0f);
    vision_map_.sample_terrain([this](float x, float y) { return terrain_.height_at(x, y); });
    intel_map_.configure(world_width_ > 0.0f ? world_width_ : 40000.0f, world_height_ > 0.0f ? world_height_ : 40000.0f);
    intel_map_.sample_terrain([this](float x, float y) { return terrain_.height_at(x, y); });
    vision_terrain_revision_ = terrain_.revision();
    vision_active_ = true;
    combat_manager_.set_sight_check([this](FactionId faction, EntityId target) { return is_visible_to(faction, target); });
    refresh_vision();
}

bool Simulation::configure_key_site_victory(const std::vector<EntityId>& sites, int required, uint32_t hold_ticks) {
    if (match_player_post_ == INVALID_ENTITY || match_result_ != -1 || sites.empty() ||
        required <= 0 || required > static_cast<int>(sites.size()) || hold_ticks == 0 ||
        match_player_faction_ == match_enemy_faction_) return false;
    std::vector<EntityId> unique = sites;
    std::sort(unique.begin(), unique.end());
    if (std::adjacent_find(unique.begin(), unique.end()) != unique.end()) return false;
    for (const auto id : unique) {
        if (!production_manager_.resource_nodes().contains(id)) return false;
    }
    key_site_victory_sites_ = std::move(unique);
    key_sites_required_ = required;
    key_site_hold_ticks_required_ = hold_ticks;
    key_sites_held_.fill(0);
    key_site_hold_ticks_.fill(0);
    match_record_.set_info("key_site_victory", std::to_string(required) + "/" +
        std::to_string(sites.size()) + " for " + std::to_string(hold_ticks) + " ticks");
    return true;
}

bool Simulation::is_airborne(EntityId entity) const {
    const auto* aircraft = component_manager_.get_component<Aircraft>(entity);
    return aircraft && aircraft->status != Aircraft::Status::ON_GROUND && aircraft->status != Aircraft::Status::CRASHED;
}

bool Simulation::is_watched(FactionId faction, EntityId entity, float x, float y) const {
    return is_airborne(entity) ? vision_map_.visible_in_sky(faction, x, y) : vision_map_.visible(faction, x, y);
}

bool Simulation::has_unit_near(FactionId faction, float x, float y, float radius) const {
    for (const auto entity : spatial_grid().query_in_region(x, y, radius)) {
        const auto* owner = component_manager_.get_component<Faction>(entity);
        const auto* position = component_manager_.get_component<Position>(entity);
        if (!owner || owner->faction_id != faction || !position || is_airborne(entity)) continue;
        if (motion::within(to_fixed(position->x) - to_fixed(x), to_fixed(position->y) - to_fixed(y), to_fixed(radius))) return true;
    }
    return false;
}

int Simulation::recon_flights_in_air(FactionId faction) const {
    int flights = 0;
    for (const auto& [plane, flight] : orders_.recon_flights) {
        (void)flight;
        const auto* owner = component_manager_.get_component<Faction>(plane);
        if (owner && owner->faction_id == faction) ++flights;
    }
    return flights;
}

void Simulation::update_recon_flights(float delta_ms) {
    constexpr float kStationRadius = 500.0f;
    constexpr uint32_t kLegTicks = 20 * 8;
    const float map_edge = pathfinding_.min_world_x_center();
    std::vector<EntityId> finished;
    for (auto& [plane, flight] : orders_.recon_flights) {
        const auto* position = component_manager_.get_component<Position>(plane);
        if (!position || get_unit_is_dead(plane)) {
            finished.push_back(plane);
            continue;
        }
        if (flight.leaving) {
            if (position->x <= map_edge + pathfinding_.cell_size()) {
                destroy_unit(plane);
                finished.push_back(plane);
            }
            continue;
        }
        if (!flight.on_station) {
            if (!motion::in_reach(position->x, position->y, flight.x, flight.y, kStationRadius)) continue;
            flight.on_station = true;
            flight.next_leg_tick = tick_;
        }
        flight.loiter_ms -= delta_ms;
        if (flight.loiter_ms <= 0.0f) {
            flight.leaving = true;
            move_unit(plane, map_edge, position->y);
        } else if (tick_ >= flight.next_leg_tick) {
            constexpr std::array<std::array<float, 2>, 4> kLegs{{{1.0f, 0.0f}, {0.0f, 1.0f}, {-1.0f, 0.0f}, {0.0f, -1.0f}}};
            const auto& leg = kLegs[static_cast<size_t>(flight.leg++ % 4)];
            move_unit(plane, flight.x + leg[0] * kStationRadius, flight.y + leg[1] * kStationRadius);
            flight.next_leg_tick = tick_ + kLegTicks;
        }
    }
    for (const auto plane : finished) orders_.recon_flights.erase(plane);
}

void Simulation::release_recon_flight(EntityId entity) {
    if (orders_.recon_flights.erase(entity) == 0) return;
    const auto* data = component_manager_.get_component<UnitData>(entity);
    auto* aircraft = component_manager_.get_component<Aircraft>(entity);
    if (!data || !aircraft) return;
    const auto prototype = get_unit_prototypes().find(static_cast<UnitType>(data->unit_type));
    if (prototype == get_unit_prototypes().end()) return;
    // The flight plan waived the plane's limits. Under orders it has its own:
    // a fresh airborne clock and the fuel rates from its unit data.
    aircraft->mission = Aircraft::Mission::PATROL;
    aircraft->airborne_time_ms = 0.0f;
    aircraft->max_airborne_time_ms = prototype->second.max_airborne_time_seconds * 1000.0f;
    aircraft->fuel_consumption_rate = prototype->second.energy_consumption_rate;
    aircraft->material_consumption_rate = prototype->second.material_consumption_rate;
}

bool Simulation::nearest_friendly_airfield(FactionId faction, float x, float y, float& ax, float& ay) const {
    return territorial_control_.get_active_installation_position_near(
        faction, InstallationType::AIRFIELD, x, y, std::numeric_limits<float>::max(), ax, ay);
}

bool Simulation::orbit_eligible(EntityId entity) const {
    const auto* aircraft = component_manager_.get_component<Aircraft>(entity);
    return aircraft && aircraft->status == Aircraft::Status::AIRBORNE &&
           aircraft->type == Aircraft::Type::CONVENTIONAL &&
           aircraft->mission != Aircraft::Mission::RECON &&
           !orders_.ferry_flights.contains(entity) && !orders_.queued_moves.contains(entity);
}

bool Simulation::begin_airfield_return(EntityId entity) {
    const auto* aircraft = component_manager_.get_component<Aircraft>(entity);
    const auto* owner = component_manager_.get_component<Faction>(entity);
    const auto* position = component_manager_.get_component<Position>(entity);
    float ax = 0.0f, ay = 0.0f;
    if (!aircraft || !owner || !position || aircraft->status != Aircraft::Status::AIRBORNE ||
        aircraft->type != Aircraft::Type::CONVENTIONAL ||
        !nearest_friendly_airfield(owner->faction_id, position->x, position->y, ax, ay)) return false;
    orders_.patrol_orders.erase(entity);
    orders_.queued_moves.erase(entity);
    orders_.ferry_flights[entity] = {false, true};
    move_unit(entity, ax, ay);
    return true;
}

void Simulation::update_air_discipline() {
    // Send a plane home while it still has the fuel (and airframe hours) to
    // get there, with a margin for the leg it flies before the order lands.
    constexpr float kReserveDistance = 300.0f;
    constexpr float kReserveSeconds = 5.0f;
    constexpr float kReserveFraction = 1.1f;
    for (const auto plane : component_manager_.entities_with<Aircraft>(entity_manager_.get_entities())) {
        const auto* aircraft = component_manager_.get_component<Aircraft>(plane);
        const auto* position = component_manager_.get_component<Position>(plane);
        const auto* owner = component_manager_.get_component<Faction>(plane);
        if (!aircraft || !position || !owner || aircraft->status != Aircraft::Status::AIRBORNE ||
            aircraft->type != Aircraft::Type::CONVENTIONAL || aircraft->mission == Aircraft::Mission::RECON ||
            orders_.ferry_flights.contains(plane) || aircraft->cruise_speed <= 0.0f) continue;
        float ax = 0.0f, ay = 0.0f;
        if (!nearest_friendly_airfield(owner->faction_id, position->x, position->y, ax, ay)) continue;
        // Reserve for the curved approach, straight final and rollout too.
        // A straight-line estimate sent fighters home too late to fly a circuit.
        const auto seconds = (motion::distance_between(position->x, position->y, ax, ay) + kReserveDistance) /
            std::min(aircraft->cruise_speed, 120.0f) + 65.0f;
        const bool low_fuel = aircraft->fuel <= (seconds * kReserveFraction + kReserveSeconds) * aircraft->fuel_consumption_rate;
        const bool low_material = aircraft->material_consumption_rate > 0.0f &&
            aircraft->material <= (seconds * kReserveFraction + kReserveSeconds) * aircraft->material_consumption_rate;
        const bool low_time = aircraft->max_airborne_time_ms > 0.0f &&
            aircraft->max_airborne_time_ms - aircraft->airborne_time_ms <= (seconds * kReserveFraction + kReserveSeconds) * 1000.0f;
        if (low_fuel || low_material || low_time) begin_airfield_return(plane);
    }
}

void Simulation::update_ferry_flights(float delta_ms) {
    std::vector<EntityId> departed;
    const float map_edge = pathfinding_.min_world_x_center();
    std::vector<EntityId> finished;
    for (auto& [plane, flight] : orders_.ferry_flights) {
        auto* position = component_manager_.get_component<Position>(plane);
        auto* aircraft = component_manager_.get_component<Aircraft>(plane);
        const auto* owner = component_manager_.get_component<Faction>(plane);
        if (flight.landed && aircraft && aircraft->status == Aircraft::Status::ON_GROUND && !get_unit_is_dead(plane)) continue;
        if (flight.taxiing && position && aircraft && flight.approach && !get_unit_is_dead(plane)) {
            // Follow the paved runway, end link, parallel taxiway and apron.
            // A slot is reserved until this aircraft takes off or is destroyed.
            const float side = flight.approach->pose.heading < 1.0f ? 1.0f : -1.0f;
            const float runway_x = flight.airfield_x + kAirfieldRunwayOffsetX;
            const float slot_y = flight.airfield_y - 94.0f + 28.0f * float(flight.parking_slot % 7);
            const float slot_x = flight.airfield_x + 43.0f + 27.0f * float(flight.parking_slot / 7);
            const std::array<std::pair<float, float>, 4> route{{
                {runway_x, flight.airfield_y + side * 291.0f},
                {flight.airfield_x + 12.0f, flight.airfield_y + side * 291.0f},
                {flight.airfield_x + 12.0f, slot_y},
                {slot_x, slot_y}
            }};
            float remaining = 8.0f * delta_ms / 1000.0f;
            while (remaining > 0.0f && flight.taxi_leg < route.size()) {
                const auto [tx, ty] = route[flight.taxi_leg];
                const float dx = tx - position->x, dy = ty - position->y;
                const auto distance = to_coord(motion::length(to_fixed(dx), to_fixed(dy)));
                if (distance <= remaining + 0.001f) {
                    position->x = tx;
                    position->y = ty;
                    remaining -= distance;
                    ++flight.taxi_leg;
                } else {
                    position->x += dx / distance * remaining;
                    position->y += dy / distance * remaining;
                    remaining = 0.0f;
                }
                flight.approach->pose.heading = to_radians(mow::sim::atan2(to_fixed(dx), to_fixed(dy)));
            }
            position->z = terrain_.height_at(position->x, position->y);
            aircraft->x = position->x;
            aircraft->y = position->y;
            flight.approach->pose.x = position->x;
            flight.approach->pose.y = position->y;
            flight.approach->pose.altitude = 0.0f;
            flight.approach->pose.speed = flight.taxi_leg < route.size() ? 8.0f : 0.0f;
            spatial_grid_.update(plane, position->x, position->y);
            if (flight.taxi_leg == route.size()) {
                flight.taxiing = false;
                flight.landed = true;
                aircraft->status = Aircraft::Status::ON_GROUND;
                aircraft->mission = Aircraft::Mission::REFUEL;
                aircraft->target_base = INVALID_ENTITY;
                aircraft->fuel = aircraft->max_fuel;
                aircraft->material = aircraft->max_material;
                aircraft->ammunition = aircraft->max_ammunition;
                aircraft->airborne_time_ms = 0.0f;
            }
            continue;
        }
        if (!position || !aircraft || !owner || get_unit_is_dead(plane) ||
            aircraft->status != Aircraft::Status::AIRBORNE) {
            finished.push_back(plane);
            continue;
        }
        float airfield_x = 0.0f;
        float airfield_y = 0.0f;
        const bool have_airfield = !flight.leaving &&
            nearest_friendly_airfield(owner->faction_id, position->x, position->y, airfield_x, airfield_y);
        if (!have_airfield && flight.sortie) {
            finished.push_back(plane);  // nowhere to land: back to orbiting
            continue;
        }
        if (!have_airfield) {
            // No airfield to land on: keep flying out of the theatre rather than loiter.
            flight.leaving = true;
            if (position->x <= map_edge + pathfinding_.cell_size()) {
                departed.push_back(plane);
                finished.push_back(plane);
            } else if (orders_.move_targets.find(plane) == orders_.move_targets.end()) {
                move_unit(plane, map_edge, position->y);
            }
            continue;
        }
        if (!flight.approach || flight.airfield_x != airfield_x || flight.airfield_y != airfield_y) {
            const auto* data = component_manager_.get_component<UnitData>(plane);
            float heading = get_unit_heading(plane);
            if (!flight.sortie) heading = std::numbers::pi_v<float> * 0.5f;
            flight.approach.emplace(position->x, position->y, heading, airfield_x, airfield_y,
                                    data ? data->speed : aircraft->cruise_speed);
            flight.airfield_x = airfield_x;
            flight.airfield_y = airfield_y;
            orders_.air_orbits.erase(plane);
            orders_.move_targets.erase(plane);
            orders_.queued_moves.erase(plane);
        }
        flight.approach->advance(delta_ms / 1000.0f);
        const auto& pose = flight.approach->pose;
        position->x = pose.x;
        position->y = pose.y;
        position->z = terrain_.height_at(pose.x, pose.y) + pose.altitude;
        aircraft->x = pose.x;
        aircraft->y = pose.y;
        if (auto* velocity = component_manager_.get_component<Velocity>(plane)) {
            const motion::Angle bearing = to_angle(pose.heading);
            velocity->x = to_coord(mow::sim::sin(bearing) * to_fixed(pose.speed));
            velocity->y = to_coord(mow::sim::cos(bearing) * to_fixed(pose.speed));
            velocity->z = 0;
        }
        spatial_grid_.update(plane, pose.x, pose.y);
        if (pose.finished) {
            int slot = 0;
            // Reuse a slot vacated by a sortie, but never one still occupied.
            while (std::any_of(orders_.ferry_flights.begin(), orders_.ferry_flights.end(), [&](const auto& entry) {
                const auto& other = entry.second;
                return entry.first != plane && other.parking_slot == slot &&
                    other.airfield_x == flight.airfield_x && other.airfield_y == flight.airfield_y &&
                    (other.landed || other.taxiing);
            })) ++slot;
            flight.parking_slot = slot;
            flight.taxiing = true;
            aircraft->status = Aircraft::Status::LANDING;
            // Ground crews service the aircraft once it has safely rolled out;
            // low-fuel sorties must not run dry while taxiing to the apron.
            aircraft->fuel = aircraft->max_fuel;
            aircraft->material = aircraft->max_material;
            aircraft->ammunition = aircraft->max_ammunition;
            aircraft->airborne_time_ms = 0.0f;
        }
    }
    for (const auto plane : finished) orders_.ferry_flights.erase(plane);
    for (const auto plane : departed) destroy_unit(plane);
}

void Simulation::update_sightings(FactionId faction) {
    auto& log = sightings_[static_cast<size_t>(faction)];
    for (auto& [id, sighting] : log) {
        (void)id;
        sighting.in_view = false;
    }
    for (const auto entity : seen_enemies(faction)) {
        if (component_manager_.get_component<Aircraft>(entity)) continue;
        const auto* position = component_manager_.get_component<Position>(entity);
        const auto* data = component_manager_.get_component<UnitData>(entity);
        // Command posts carry generic unit data, but a found one stays found.
        const bool mobile = data && data->speed > 0.0f && entity != match_player_post_ && entity != match_enemy_post_;
        log[entity] = {position->x, position->y, data ? data->unit_type : -1, tick_, mobile, true};
    }
    for (auto it = log.begin(); it != log.end();) {
        const auto& sighting = it->second;
        const bool seen_gone = !sighting.in_view && get_unit_is_dead(it->first) && vision_map_.visible(faction, sighting.x, sighting.y);
        const bool checked = !sighting.in_view && vision_map_.visible(faction, sighting.x, sighting.y) &&
                             has_unit_near(faction, sighting.x, sighting.y, kSightingCheckedMeters);
        const bool stale = !sighting.in_view && sighting.mobile && tick_ - sighting.tick > kSightingMemoryTicks;
        it = seen_gone || checked || stale ? log.erase(it) : std::next(it);
    }
}

void Simulation::refresh_vision() {
    if (vision_terrain_revision_ != terrain_.revision()) {
        vision_map_.sample_terrain([this](float x, float y) { return terrain_.height_at(x, y); });
        intel_map_.sample_terrain([this](float x, float y) { return terrain_.height_at(x, y); });
        vision_terrain_revision_ = terrain_.revision();
    }
    vision_map_.clear();
    intel_map_.clear();
    for (const auto& source : vision_sources_) vision_map_.reveal(source.faction, source.x, source.y, source.radius, source.eye_height);
    for (const auto entity : component_manager_.entities_with<Position, Faction>(entity_manager_.get_entities())) {
        const auto* sensor = component_manager_.get_component<UnitData>(entity);
        const auto* health = component_manager_.get_component<Health>(entity);
        if (!sensor || (sensor->view_range <= 0.0f && sensor->intel_range <= 0.0f) || (health && (health->is_dead || health->current <= 0.0f))) continue;
        const auto* position = component_manager_.get_component<Position>(entity);
        intel_map_.reveal(component_manager_.get_component<Faction>(entity)->faction_id,
                          position->x, position->y, sensor->intel_range,
                          is_airborne(entity) ? kAircraftEyeHeight : kGroundEyeHeight);
        vision_map_.reveal(component_manager_.get_component<Faction>(entity)->faction_id, position->x, position->y, sensor->view_range,
                           is_airborne(entity) ? kAircraftEyeHeight : kGroundEyeHeight);
    }
    for (const EntityId post : {match_player_post_, match_enemy_post_}) {
        const auto* faction = component_manager_.get_component<Faction>(post);
        if (faction) update_sightings(faction->faction_id);
    }
    // Radar grants current anonymous contacts, not identity, sight or a lock.
    for (size_t side = 0; side < radar_contacts_.size(); ++side) {
        auto& contacts = radar_contacts_[side];
        contacts.clear();
        std::set<std::pair<int, int>> cells;
        const auto faction = static_cast<FactionId>(side);
        for (const auto entity : entity_manager_.get_entities()) {
            const auto* owner = component_manager_.get_component<Faction>(entity);
            const auto* position = component_manager_.get_component<Position>(entity);
            if (!owner || !position || owner->faction_id == faction || get_unit_is_dead(entity) ||
                is_watched(faction, entity, position->x, position->y)) continue;
            const bool detected = is_airborne(entity) ? intel_map_.visible_in_sky(faction, position->x, position->y)
                                                      : intel_map_.visible(faction, position->x, position->y);
            if (detected) cells.emplace(static_cast<int>(motion::grid_cell(position->x, VisionMap::kCellSize)),
                                        static_cast<int>(motion::grid_cell(position->y, VisionMap::kCellSize)));
        }
        for (const auto& [x,y] : cells) contacts.push_back({static_cast<Coord>(x * 100 + 50), static_cast<Coord>(y * 100 + 50)});
    }
    update_air_threat_reports();
    ++vision_revision_;
}

std::vector<EntityId> Simulation::seen_enemies(FactionId faction) const {
    std::vector<EntityId> seen;
    for (const auto entity : entity_manager_.get_entities()) {
        const auto* owner = component_manager_.get_component<Faction>(entity);
        const auto* position = component_manager_.get_component<Position>(entity);
        const auto* health = component_manager_.get_component<Health>(entity);
        if (!owner || !position || owner->faction_id == faction || (health && health->is_dead)) continue;
        if (is_watched(faction, entity, position->x, position->y)) seen.push_back(entity);
    }
    std::sort(seen.begin(), seen.end());
    return seen;
}

void Simulation::record_external_action(std::string name, std::vector<double> args) {
    match_record_.add_action(tick_, std::move(name), std::move(args));
}

void Simulation::play_back_commands(std::vector<InputCommand> commands) {
    std::stable_sort(commands.begin(), commands.end(), [](const InputCommand& a, const InputCommand& b) { return a.tick_id < b.tick_id; });
    playback_ = std::move(commands);
    playback_cursor_ = 0;
}

// Orders that ran at this tick go back into the queue in their original order,
// so formations regroup exactly as they did.
void Simulation::feed_playback() {
    std::vector<InputCommand> due;
    while (playback_cursor_ < playback_.size() && playback_[playback_cursor_].tick_id <= tick_) {
        if (playback_[playback_cursor_].tick_id == tick_) due.push_back(playback_[playback_cursor_]);
        ++playback_cursor_;
    }
    if (!due.empty()) command_manager_.inject_local_commands(due);
}

uint64_t Simulation::state_hash() const {
    uint64_t hash = 1469598103934665603ull;
    const auto mix = [&hash](const void* data, size_t size) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (size_t index = 0; index < size; ++index) {
            hash ^= bytes[index];
            hash *= 1099511628211ull;
        }
    };
    mix(&tick_, sizeof(tick_));
    auto entities = entity_manager_.get_entities();
    std::sort(entities.begin(), entities.end());
    for (const EntityId entity : entities) {
        mix(&entity, sizeof(entity));
        if (const auto* faction = component_manager_.get_component<Faction>(entity)) mix(&faction->faction_id, sizeof(faction->faction_id));
        if (const auto* position = component_manager_.get_component<Position>(entity)) {
            mix(&position->x, sizeof(position->x));
            mix(&position->y, sizeof(position->y));
        }
        if (const auto* health = component_manager_.get_component<Health>(entity)) {
            mix(&health->current, sizeof(health->current));
            mix(&health->is_dead, sizeof(health->is_dead));
        }
    }
    for (const FactionId faction : {FactionId::ELITE_PRECISION, FactionId::MASS_WARFARE, FactionId::INDUSTRIAL_EXPERIMENTAL}) {
        if (const auto* resources = production_manager_.tactical_resources(production_manager_.faction_storage(faction))) {
            mix(&resources->materials.current, sizeof(resources->materials.current));
            mix(&resources->fuel.current, sizeof(resources->fuel.current));
        }
    }
    for (const auto& [id, node] : power_grid_.nodes()) {
        mix(&id, sizeof(id));
        mix(&node.owner, sizeof(node.owner));
    }
    for (const auto& [id, line] : power_grid_.lines()) {
        mix(&id, sizeof(id));
        mix(&line.owner, sizeof(line.owner));
        mix(&line.intact, sizeof(line.intact));
        mix(&line.repair_remaining_ms, sizeof(line.repair_remaining_ms));
    }
    mix(&match_result_, sizeof(match_result_));
    mix(&match_victory_reason_, sizeof(match_victory_reason_));
    for (const auto held : key_sites_held_) mix(&held, sizeof(held));
    for (const auto ticks : key_site_hold_ticks_) mix(&ticks, sizeof(ticks));
    return hash;
}

MatchSample Simulation::sample_factions() const {
    MatchSample sample;
    sample.tick = tick_;
    for (const EntityId entity : entity_manager_.get_entities()) {
        const auto* faction = component_manager_.get_component<Faction>(entity);
        const auto* data = component_manager_.get_component<UnitData>(entity);
        const auto* health = component_manager_.get_component<Health>(entity);
        const auto* position = component_manager_.get_component<Position>(entity);
        const auto index = faction ? static_cast<size_t>(faction->faction_id) : sample.factions.size();
        if (index >= sample.factions.size() || !data || !position || (health && health->is_dead)) continue;
        auto& summary = sample.factions[index];
        ++summary.units;
        if (data->speed > 0.0f && component_manager_.get_component<Weapon>(entity) &&
            entity != match_player_post_ && entity != match_enemy_post_) {
            ++summary.fighters;
            summary.army_x += position->x;
            summary.army_y += position->y;
        }
    }
    for (size_t index = 0; index < sample.factions.size(); ++index) {
        auto& summary = sample.factions[index];
        if (summary.fighters > 0) {
            summary.army_x /= static_cast<float>(summary.fighters);
            summary.army_y /= static_cast<float>(summary.fighters);
        }
        if (const auto* resources = production_manager_.tactical_resources(production_manager_.faction_storage(static_cast<FactionId>(index)))) {
            summary.materials = resources->materials.current;
        }
    }
    return sample;
}

void Simulation::record_match_tick() {
    if (!match_record_.recording()) return;
    for (size_t faction = 0; faction < sightings_.size(); ++faction) {
        if (!sightings_[faction].empty()) match_record_.note_first_contact(faction, tick_);
    }
    if (tick_ % MatchRecord::kHashEveryTicks == 0) match_record_.add_hash(tick_, state_hash());
    if (tick_ % MatchRecord::kSampleEveryTicks == 0) match_record_.add_sample(sample_factions());
    if (match_result_ != -1) {
        match_record_.add_hash(tick_, state_hash());
        match_record_.add_sample(sample_factions());
        match_record_.finish(tick_, match_result_, match_seconds());
    }
}

void Simulation::update_match_result() {
    if (match_result_ != -1 || match_player_post_ == INVALID_ENTITY) return;
    const bool player_lost = get_unit_is_dead(match_player_post_);
    const bool enemy_lost = get_unit_is_dead(match_enemy_post_);
    if (player_lost || enemy_lost) {
        match_result_ = player_lost == enemy_lost ? 2 : player_lost ? 1 : 0;
        match_victory_reason_ = 0;
        return;
    }
    if (key_site_victory_sites_.empty()) return;
    key_sites_held_.fill(0);
    const auto count_owned = [this](EntityId id, int owner) {
        if (owner >= 0 && static_cast<size_t>(owner) < key_sites_held_.size() &&
            std::binary_search(key_site_victory_sites_.begin(), key_site_victory_sites_.end(), id))
            ++key_sites_held_[static_cast<size_t>(owner)];
    };
    for (const auto& site : material_sites()) count_owned(site.id, site.owner);
    for (const auto& depot : fuel_depots()) count_owned(depot.id, depot.owner);
    for (const auto faction : {match_player_faction_, match_enemy_faction_}) {
        const size_t index = static_cast<size_t>(faction);
        if (index >= key_site_hold_ticks_.size()) continue;
        key_site_hold_ticks_[index] = key_sites_held_[index] >= key_sites_required_
            ? key_site_hold_ticks_[index] + 1 : 0;
    }
    const bool player_held = key_site_hold_ticks_[static_cast<size_t>(match_player_faction_)] >= key_site_hold_ticks_required_;
    const bool enemy_held = key_site_hold_ticks_[static_cast<size_t>(match_enemy_faction_)] >= key_site_hold_ticks_required_;
    if (player_held || enemy_held) {
        match_result_ = player_held == enemy_held ? 2 : player_held ? 0 : 1;
        match_victory_reason_ = 1;
    }
}

void Simulation::update_fuel_supply(float delta_ms) {
    update_site_captures();
    std::erase_if(fuel_captures_, [this](const FuelCapture& capture) {
        const auto depot = production_manager_.resource_nodes().find(capture.depot);
        const auto* position = component_manager_.get_component<Position>(capture.unit);
        const auto* faction = component_manager_.get_component<Faction>(capture.unit);
        const auto* health = component_manager_.get_component<Health>(capture.unit);
        if (depot == production_manager_.resource_nodes().end() || !position || !faction ||
            (health && health->is_dead)) return true;
        const float depot_x = depot->second.x;
        const float depot_y = depot->second.y;
        if (motion::in_reach(position->x, position->y, depot_x, depot_y, kFuelDepotCaptureRadius)) {
            // Both sides know this without sight: one is standing on the depot
            // and the other has just stopped receiving its fuel.
            const EntityId previous = production_manager_.fuel_depot_holder(capture.depot);
            if (previous != production_manager_.faction_storage(faction->faction_id)) {
                record_radio_event(RadioEventKind::FUEL_DEPOT_SECURED, faction->faction_id, depot_x, depot_y, 1, capture.depot);
                for (size_t side = 0; side < FACTION_COUNT && previous != INVALID_ENTITY; ++side) {
                    if (production_manager_.faction_storage(static_cast<FactionId>(side)) == previous) {
                        record_radio_event(RadioEventKind::FUEL_DEPOT_LOST, static_cast<FactionId>(side), depot_x, depot_y, 1, capture.depot);
                    }
                }
            }
            production_manager_.assign_fuel_depot(capture.depot, production_manager_.faction_storage(faction->faction_id), true);
            return true;
        }
        const auto target = orders_.move_targets.find(capture.unit);
        return target == orders_.move_targets.end() ||
            !motion::in_reach(target->second.arrival.x, target->second.arrival.y, depot_x, depot_y, kFuelDepotCaptureRadius);
    });

    (void)delta_ms;
    std::erase_if(fuel_shipments_, [this](FuelShipment& shipment) {
        auto& reason = fuel_supply_reasons_[static_cast<size_t>(shipment.faction)];
        const auto* position = component_manager_.get_component<Position>(shipment.transport);
        if (!position || get_unit_is_dead(shipment.transport)) {
            reason = shipment.port_id != 0 ? "FUEL SHIPMENT SUNK" : "FUEL SHIPMENT SHOT DOWN";
            if (shipment.port_id != 0) ++ships_lost_[static_cast<size_t>(shipment.faction)];
            return true;
        }
        if (shipment.port_id != 0) {
            const Port* port = port_network_.port(shipment.port_id);
            if (!port) return true;
            const auto distance = motion::distance_between(position->x, position->y, port->berth_x, port->berth_y);
            const auto* ship = component_manager_.get_component<UnitData>(shipment.transport);
            shipment.remaining_ms = std::max(0.0f, distance - kPortBerthRadius) / std::max(ship ? ship->speed : 20.0f, 1.0f) * 1000.0f;
            // The ship waits at the berth until its side holds the port.
            if (distance > kPortBerthRadius || port->owner != static_cast<int>(shipment.faction) || port->destroyed) return false;
            destroy_unit(shipment.transport);
            production_manager_.update_storage(production_manager_.faction_storage(shipment.faction), 0.0f, kFuelShipmentLoad);
            reason = "FUEL SHIPMENT DELIVERED";
            return true;
        }
        const auto distance = motion::distance_between(position->x, position->y, shipment.x, shipment.y);
        const auto* data = component_manager_.get_component<UnitData>(shipment.transport);
        shipment.remaining_ms = std::max(0.0f, distance - kFuelShipmentLandingRadius) /
            std::max(data ? data->speed : 90.0f, 1.0f) * 1000.0f;
        if (distance > kFuelShipmentLandingRadius) return false;
        // Landed: the aircraft is unloaded and leaves the theatre.
        destroy_unit(shipment.transport);
        if (territorial_control_.active_installation_count(shipment.faction, InstallationType::AIRFIELD) == 0) {
            reason = "FUEL SHIPMENT LOST // NO AIRFIELD";
            return true;
        }
        production_manager_.update_storage(production_manager_.faction_storage(shipment.faction), 0.0f, kFuelShipmentLoad);
        reason = "FUEL SHIPMENT DELIVERED";
        return true;
    });
}

std::string Simulation::fuel_shipment_refusal(FactionId player, bool by_sea) const {
    if (fuel_shipment(player)) return "FUEL SHIPMENT ALREADY INBOUND";
    Coord x = 0.0f, y = 0.0f;
    if (!by_sea && !territorial_control_.get_active_installation_position(player, InstallationType::AIRFIELD, x, y)) {
        return "AIRFIELD REQUIRED FOR FUEL SHIPMENTS";
    }
    const auto storage = production_manager_.storages().find(production_manager_.faction_storage(player));
    if (storage == production_manager_.storages().end()) return "NO FUEL STORE";
    const auto& funds = storage->second.tactical;
    if (by_sea) {
        if (!cargo_ship_type(player)) return "NO CARGO SHIP";
        if (port_network_.owned_by(static_cast<int>(player)).empty()) return "NO PORT HELD";
        if (port_network_.usable_by(static_cast<int>(player)).empty()) return "PORT DESTROYED";
        if (choose_port(player) == 0) return "SEA LANE CONTESTED";
    }
    if (funds.fuel.capacity - funds.fuel.current < kFuelShipmentLoad) return "FUEL STORAGE FULL";
    if (!by_sea && !cargo_aircraft_type(player)) return "NO CARGO AIRCRAFT";
    if (at_unit_cap(player)) return "UNIT CAP REACHED";
    if (funds.materials.current < kFuelShipmentMaterialCost) return "INSUFFICIENT MATERIALS";
    return {};
}

bool Simulation::request_fuel_shipment(FactionId player) {
    auto& reason = fuel_supply_reasons_[static_cast<size_t>(player)];
    if (fuel_shipment(player)) {
        reason = "FUEL SHIPMENT ALREADY INBOUND";
        return false;
    }
    float x = 0.0f;
    float y = 0.0f;
    if (!territorial_control_.get_active_installation_position(player, InstallationType::AIRFIELD, x, y)) {
        reason = "AIRFIELD REQUIRED FOR FUEL SHIPMENTS";
        return false;
    }
    const auto storage = production_manager_.storages().find(production_manager_.faction_storage(player));
    if (storage == production_manager_.storages().end()) return false;
    const auto& funds = storage->second.tactical;
    if (funds.fuel.capacity - funds.fuel.current < kFuelShipmentLoad) {
        reason = "FUEL STORAGE FULL";
        return false;
    }
    const auto cargo = cargo_aircraft_type(player);
    if (!cargo) {
        reason = "NO CARGO AIRCRAFT";
        return false;
    }
    if (at_unit_cap(player)) {
        reason = "UNIT CAP REACHED";
        return false;
    }
    if (funds.materials.current < kFuelShipmentMaterialCost ||
        !production_manager_.deduct_faction_resources(player, kFuelShipmentMaterialCost, 0.0f)) {
        reason = "INSUFFICIENT MATERIALS";
        return false;
    }
    // The cargo aircraft enters at the west map edge level with its airfield and
    // flies straight there, so anything under its path can shoot at it.
    const EntityId transport = launch_cargo_aircraft(player, x, y);
    if (transport == INVALID_ENTITY) {
        production_manager_.update_storage(production_manager_.faction_storage(player), kFuelShipmentMaterialCost, 0.0f);
        reason = "UNIT CAP REACHED";
        return false;
    }
    const float entry_x = pathfinding_.min_world_x_center() - pathfinding_.cell_size();
    const float total_ms = std::max(0.0f, x - entry_x - kFuelShipmentLandingRadius) / get_unit_prototypes().at(*cargo).speed * 1000.0f;
    fuel_shipments_.push_back({player, x, y, total_ms, transport, total_ms});
    reason = "FUEL SHIPMENT INBOUND";
    return true;
}

bool Simulation::request_sea_fuel_shipment(FactionId player) {
    auto& reason = fuel_supply_reasons_[static_cast<size_t>(player)];
    if (fuel_shipment(player)) {
        reason = "FUEL SHIPMENT ALREADY INBOUND";
        return false;
    }
    const auto storage = production_manager_.storages().find(production_manager_.faction_storage(player));
    if (storage == production_manager_.storages().end()) return false;
    const auto& funds = storage->second.tactical;
    if (!cargo_ship_type(player)) {
        reason = "NO CARGO SHIP";
        return false;
    }
    if (port_network_.owned_by(static_cast<int>(player)).empty()) {
        reason = "NO PORT HELD";
        return false;
    }
    if (port_network_.usable_by(static_cast<int>(player)).empty()) {
        reason = "PORT DESTROYED";
        return false;
    }
    const uint32_t port_id = choose_port(player);
    if (port_id == 0) {
        reason = "SEA LANE CONTESTED";
        return false;
    }
    if (funds.fuel.capacity - funds.fuel.current < kFuelShipmentLoad) {
        reason = "FUEL STORAGE FULL";
        return false;
    }
    if (at_unit_cap(player)) {
        reason = "UNIT CAP REACHED";
        return false;
    }
    if (funds.materials.current < kFuelShipmentMaterialCost ||
        !production_manager_.deduct_faction_resources(player, kFuelShipmentMaterialCost, 0.0f)) {
        reason = "INSUFFICIENT MATERIALS";
        return false;
    }
    const Port& port = *port_network_.port(port_id);
    const EntityId ship = launch_cargo_ship(player, port);
    if (ship == INVALID_ENTITY) {
        production_manager_.update_storage(production_manager_.faction_storage(player), kFuelShipmentMaterialCost, 0.0f);
        reason = "UNIT CAP REACHED";
        return false;
    }
    const float speed = std::max(get_unit_prototypes().at(*cargo_ship_type(player)).speed, 1.0f);
    const auto total_ms = motion::distance_between(port.entry_x, port.entry_y, port.berth_x, port.berth_y) / speed * 1000.0f;
    FuelShipment shipment{player, port.berth_x, port.berth_y, total_ms, ship, total_ms};
    shipment.port_id = port_id;
    fuel_shipments_.push_back(shipment);
    reason = "FUEL SHIPMENT INBOUND BY SEA";
    return true;
}

const FuelShipment* Simulation::fuel_shipment(FactionId faction) const {
    for (const auto& shipment : fuel_shipments_) {
        if (shipment.faction == faction) return &shipment;
    }
    return nullptr;
}

// Where a unit goes to work on a station or line: the station itself, or the
// nearest stretch of the line it can stand on.
bool Simulation::power_work_point(EntityId unit, PowerOrder order, uint32_t target, float& x, float& y) const {
    const auto* position = component_manager_.get_component<Position>(unit);
    if (!position) return false;
    const auto& navigation = navigation_for(unit);
    const auto reachable = [&](float px, float py) {
        return navigation.is_walkable(navigation.to_grid_x(px), navigation.to_grid_y(py)) &&
            (!theater_water_rules_enabled_ || is_land_position(px, py));
    };
    if (order == PowerOrder::CAPTURE_STATION) {
        const PowerNode* node = power_grid_.node(target);
        if (!node) return false;
        if (reachable(node->x, node->y)) { x = node->x; y = node->y; return true; }
        // A station's own ground may be blocked; stop beside it.
        for (const float ring : {15.0f, 30.0f}) {
            for (int step = 0; step < 8; ++step) {
                const motion::Angle bearing = motion::Angle::from_raw(static_cast<std::uint32_t>(step) << 29);
                const Coord px = to_coord(to_fixed(node->x) + mow::sim::cos(bearing) * to_fixed(ring));
                const Coord py = to_coord(to_fixed(node->y) + mow::sim::sin(bearing) * to_fixed(ring));
                if (reachable(px, py)) { x = px; y = py; return true; }
            }
        }
        return false;
    }
    // A repair is done at the break; other work anywhere along the line.
    const PowerLine* line = power_grid_.line(target);
    if (!line) return false;
    const bool at_break = order == PowerOrder::REPAIR_LINE;
    const float from_x = at_break ? line->cut_x : position->x;
    const float from_y = at_break ? line->cut_y : position->y;
    float best = std::numeric_limits<float>::infinity();
    for (const auto& point : power_grid_.sample_line(target, 20.0f)) {
        const auto distance = motion::distance_between(from_x, from_y, point[0], point[1]);
        if (distance >= best || !reachable(point[0], point[1])) continue;
        best = distance;
        x = point[0];
        y = point[1];
    }
    return std::isfinite(best);
}

std::string Simulation::power_order_refusal(EntityId unit, PowerOrder order, uint32_t target) const {
    const auto* faction = component_manager_.get_component<Faction>(unit);
    const auto* health = component_manager_.get_component<Health>(unit);
    if (!faction || !health || health->is_dead) return "NO UNIT TO SEND";
    if (component_manager_.get_component<Aircraft>(unit) || component_manager_.get_component<NavalVessel>(unit))
        return "GROUND UNIT REQUIRED";
    const int side = static_cast<int>(faction->faction_id);
    if (order == PowerOrder::CAPTURE_STATION) {
        const PowerNode* node = power_grid_.node(target);
        if (!node || node->kind != PowerNodeKind::STATION) return "NO POWER STATION THERE";
        if (node->owner == side) return "POWER STATION ALREADY HELD";
    } else {
        const PowerLine* line = power_grid_.line(target);
        if (!line) return "NO POWER LINE THERE";
        switch (order) {
            case PowerOrder::CAPTURE_LINE:
                if (!line->intact) return "POWER LINE IS DOWN // ENGINEER MUST REPAIR IT";
                if (line->owner == side) return "POWER LINE ALREADY HELD";
                break;
            case PowerOrder::SEVER_LINE:
                if (!line->intact) return "POWER LINE ALREADY DOWN";
                break;
            case PowerOrder::REPAIR_LINE: {
                if (line->intact) return "POWER LINE IS INTACT";
                if (line->repair_remaining_ms > 0.0f) return "POWER LINE REPAIR UNDER WAY";
                if (!is_construction_unit(unit)) return "ENGINEER REQUIRED TO REPAIR POWER LINES";
                const auto* funds = production_manager_.tactical_resources(production_manager_.faction_storage(faction->faction_id));
                if (!funds || funds->materials.current < power_grid_.repair_cost(target)) return "INSUFFICIENT MATERIALS";
                break;
            }
            default:
                return "UNKNOWN POWER ORDER";
        }
    }
    float x = 0.0f;
    float y = 0.0f;
    if (!power_work_point(unit, order, target, x, y)) return "NO GROUND ROUTE TO IT";
    return {};
}

size_t Simulation::issue_power_command(EntityId unit, FactionId faction, PowerOrder order, uint32_t target) {
    if (!power_order_refusal(unit, order, target).empty()) return 0;
    return issue_commands({unit}, faction, CommandType::HARVEST, 0.0f, 0.0f, power_order_extra(order, target));
}

void Simulation::order_power_work(EntityId unit, uint32_t extra) {
    const auto order = static_cast<PowerOrder>((extra >> 16) & 0xFFu);
    const uint32_t target = extra & 0xFFFFu;
    float x = 0.0f;
    float y = 0.0f;
    if (!power_order_refusal(unit, order, target).empty() || !power_work_point(unit, order, target, x, y)) return;
    // One errand at a time: a new one replaces any capture the unit was on.
    std::erase_if(fuel_captures_, [unit](const FuelCapture& capture) { return capture.unit == unit; });
    std::erase_if(site_captures_, [unit](const SiteCapture& capture) { return capture.unit == unit; });
    std::erase_if(power_tasks_, [unit](const PowerTask& task) { return task.unit == unit; });
    power_tasks_.push_back({unit, order, target, x, y});
    move_unit(unit, x, y);
}

void Simulation::update_power_grid(float delta_ms) {
    if (!power_grid_.active()) return;
    std::erase_if(power_tasks_, [this](const PowerTask& task) {
        const auto* position = component_manager_.get_component<Position>(task.unit);
        const auto* faction = component_manager_.get_component<Faction>(task.unit);
        const auto* health = component_manager_.get_component<Health>(task.unit);
        if (!position || !faction || (health && health->is_dead)) return true;
        const int side = static_cast<int>(faction->faction_id);
        const PowerNode* station = task.order == PowerOrder::CAPTURE_STATION ? power_grid_.node(task.target) : nullptr;
        const auto at = [position](Coord x, Coord y) { return motion::in_reach(position->x, position->y, x, y, kPowerWorkRadius); };
        const bool arrived = station
            ? at(station->x, station->y) || at(task.x, task.y)
            : task.order == PowerOrder::REPAIR_LINE
                ? at(task.x, task.y)
                : power_grid_.distance_to_line(task.target, position->x, position->y) <= kPowerWorkRadius;
        if (arrived) {
            switch (task.order) {
                case PowerOrder::CAPTURE_STATION: power_grid_.capture_station(task.target, side); break;
                case PowerOrder::CAPTURE_LINE: power_grid_.capture_line(task.target, side); break;
                case PowerOrder::SEVER_LINE: power_grid_.sever_line(task.target, position->x, position->y); break;
                case PowerOrder::REPAIR_LINE: {
                    const PowerLine* line = power_grid_.line(task.target);
                    if (!line || line->intact || line->repair_remaining_ms > 0.0f) break;
                    // Paid when the work starts, like any construction.
                    if (!production_manager_.deduct_faction_resources(faction->faction_id, power_grid_.repair_cost(task.target), 0.0f)) {
                        power_notices_[static_cast<size_t>(side)] = "POWER LINE REPAIR REFUSED // INSUFFICIENT MATERIALS";
                        break;
                    }
                    power_grid_.begin_repair(task.target, side);
                    power_notices_[static_cast<size_t>(side)].clear();
                    break;
                }
            }
            return true;
        }
        // A unit sent elsewhere, or one that has stopped short, gives up.
        const auto target = orders_.move_targets.find(task.unit);
        return target == orders_.move_targets.end() ||
            !motion::in_reach(target->second.arrival.x, target->second.arrival.y, task.x, task.y, kPowerWorkRadius);
    });
    power_grid_.update(delta_ms);
    for (size_t side = 0; side < FACTION_COUNT; ++side) {
        const EntityId storage = production_manager_.faction_storage(static_cast<FactionId>(side));
        if (storage == INVALID_ENTITY) continue;
        const PowerSupply supply = power_grid_.supply(static_cast<int>(side));
        production_manager_.set_tactical_power(storage, supply.generation_mw, supply.demand_mw);
    }
}

const std::string& Simulation::fuel_supply_reason(FactionId faction) const {
    return fuel_supply_reasons_[static_cast<size_t>(faction)];
}

bool Simulation::assign_fuel_depot(EntityId depot, FactionId holder) {
    const auto node = production_manager_.resource_nodes().find(depot);
    const EntityId storage = production_manager_.faction_storage(holder);
    if (node == production_manager_.resource_nodes().end() || storage == INVALID_ENTITY ||
        node->second.type != ResourceNode::Type::ENERGY) return false;
    production_manager_.assign_fuel_depot(depot, storage, false);
    return true;
}

bool Simulation::assign_material_site(EntityId site, FactionId holder) {
    const auto node = production_manager_.resource_nodes().find(site);
    const EntityId line = production_manager_.faction_line(holder);
    if (node == production_manager_.resource_nodes().end() || line == INVALID_ENTITY ||
        node->second.type == ResourceNode::Type::ENERGY) return false;
    EntityId extractor_id = INVALID_ENTITY;
    EntityId node_id = INVALID_ENTITY;
    if (!production_manager_.find_or_create_extractor(node->second.x, node->second.y, extractor_id, node_id) || node_id != site) return false;
    production_manager_.extractors().at(extractor_id).storage_id = line;
    return true;
}

std::vector<FuelDepotStatus> Simulation::fuel_depots() const {
    std::vector<FuelDepotStatus> depots;
    for (const auto& [id, node] : production_manager_.resource_nodes()) {
        if (node.type != ResourceNode::Type::ENERGY) continue;
        FuelDepotStatus status{id, node.x, node.y, node.amount, node.max_amount};
        const EntityId holder = production_manager_.fuel_depot_holder(id);
        for (size_t faction = 0; faction < FACTION_COUNT && holder != INVALID_ENTITY; ++faction) {
            if (production_manager_.faction_storage(static_cast<FactionId>(faction)) == holder) {
                status.owner = static_cast<int>(faction);
            }
        }
        for (const auto& capture : fuel_captures_) {
            const auto* faction = component_manager_.get_component<Faction>(capture.unit);
            if (capture.depot != id || !faction) continue;
            status.capturing = true;
            status.capturing_faction = static_cast<int>(faction->faction_id);
        }
        depots.push_back(status);
    }
    std::sort(depots.begin(), depots.end(),
        [](const FuelDepotStatus& a, const FuelDepotStatus& b) { return a.id < b.id; });
    return depots;
}

bool Simulation::begin_control_point_battle(const std::vector<ControlPointDefinition>& points,
                                            FactionId player, FactionId enemy, float hold_duration_ms) {
    return control_point_battle_.begin(points, player, enemy, hold_duration_ms);
}

bool Simulation::configure_reinforcement_delivery(float x, float y, float radius, FactionId owner) {
    float airfield_x = 0.0f;
    float airfield_y = 0.0f;
    const size_t airfield_count = territorial_control_.active_installation_count(owner, InstallationType::AIRFIELD);
    if (airfield_count == 0 || !territorial_control_.get_active_installation_position(owner, InstallationType::AIRFIELD, airfield_x, airfield_y)) {
        reinforcement_delivery_.reject("AIRFIELD REQUIRED FOR REINFORCEMENTS");
        return false;
    }
    if (!reinforcement_delivery_.configure(airfield_x, airfield_y, radius, owner)) return false;
    if (airfield_count == 1) return reinforcement_delivery_.select_airfield(airfield_x, airfield_y);
    reinforcement_delivery_.require_airfield_selection();
    return true;
}

bool Simulation::select_reinforcement_delivery_zone(FactionId player, float x, float y) {
    if (player != reinforcement_delivery_.owner()) return false;
    float airfield_x = 0.0f;
    float airfield_y = 0.0f;
    if (!territorial_control_.get_active_installation_position_near(player, InstallationType::AIRFIELD,
                                                                     x, y, 1000.0f, airfield_x, airfield_y)) {
        reinforcement_delivery_.require_airfield_selection();
        return false;
    }
    return reinforcement_delivery_.select_airfield(airfield_x, airfield_y);
}

bool Simulation::request_reinforcement_delivery(FactionId player) {
    if (player != reinforcement_delivery_.owner()) return false;
    const auto& package = reinforcement_delivery_.package();
    const EntityId line = production_manager_.faction_line(player);
    const auto storage = production_manager_.storages().find(line);
    const bool funded = storage != production_manager_.storages().end() &&
        storage->second.tactical.materials.current >= package.material_cost;
    if (!reinforcement_delivery_.request(funded, !at_unit_cap(player))) return false;
    return production_manager_.deduct_faction_resources(player, package.material_cost, 0.0f);
}

void Simulation::set_reinforcement_resources(FactionId faction, float material, float energy) {
    const EntityId line = production_manager_.faction_line(faction);
    auto storage = production_manager_.storages().find(line);
    if (storage == production_manager_.storages().end()) return;
    storage->second.metal_storage = std::max(0.0f, material);
    storage->second.energy_storage = std::max(0.0f, energy);
    storage->second.tactical.materials.current = storage->second.metal_storage;
    storage->second.tactical.fuel.current = std::min(storage->second.energy_storage,
                                                       storage->second.tactical.fuel.capacity);
}

float Simulation::get_unit_x(EntityId entity) const {
    auto* pos = component_manager_.get_component<Position>(entity);
    return pos ? pos->x : 0.0f;
}

float Simulation::get_unit_y(EntityId entity) const {
    auto* pos = component_manager_.get_component<Position>(entity);
    return pos ? pos->y : 0.0f;
}

bool Simulation::has_move_target(EntityId entity) const {
    return orders_.move_targets.find(entity) != orders_.move_targets.end();
}

bool Simulation::is_making_room(EntityId entity) const {
    const auto* steering = component_manager_.get_component<GroundSteering>(entity);
    return steering && steering->yielding && orders_.move_targets.find(entity) != orders_.move_targets.end();
}

bool Simulation::get_unit_route(EntityId entity, std::vector<std::pair<float, float>>& route) const {
    route.clear();
    const auto target = orders_.move_targets.find(entity);
    const auto* position = component_manager_.get_component<Position>(entity);
    if (target == orders_.move_targets.end() || !position) return false;
    route.emplace_back(position->x, position->y);
    if (!trace_route_leg(entity, position->x, position->y, target->second, route)) return true;
    // Each queued leg starts where the previous one arrives.
    if (const auto queue = orders_.queued_moves.find(entity); queue != orders_.queued_moves.end()) {
        for (const auto& waypoint : queue->second) {
            const auto [from_x, from_y] = route.back();
            if (!trace_route_leg(entity, from_x, from_y, waypoint, route)) break;
        }
    }
    return true;
}

// Appends one leg's turns and arrival point after (from_x, from_y), which the
// caller has already placed in `route`. Returns false when the leg stopped
// short (the point cap or a dead end), so later legs cannot follow it.
bool Simulation::trace_route_leg(EntityId entity, float from_x, float from_y, const MoveTarget& target,
                                 std::vector<std::pair<float, float>>& route) const {
    const auto& navigation = navigation_for(entity);
    const float arrival_x = target.arrival.x;
    const float arrival_y = target.arrival.y;
    const float route_x = target.strategic_route.x;
    const float route_y = target.strategic_route.y;

    // Walk the same flow field update_movement steers by. The unit drives in
    // its cell's flow direction from wherever it stands in that cell, so step
    // whole cells from the unit's own position rather than snapping to cell
    // centres. A corner is a cell where that direction changes. Once the
    // arrival point is in line of sight the movement system drives straight
    // at it, so the walk ends there.
    constexpr int MAX_TRACE_CELLS = 4096;
    const float cell = navigation.cell_size();
    float x = from_x;
    float y = from_y;
    std::pair<float, float> heading{0.0f, 0.0f};
    bool reaches_arrival = navigation.has_line_of_sight(x, y, arrival_x, arrival_y);
    for (int step = 0; !reaches_arrival && step < MAX_TRACE_CELLS &&
            route.size() + 2 < MAX_ROUTE_POINTS; ++step) {
        const auto direction = navigation.flow_direction(x, y, route_x, route_y);
        if (direction.first == 0.0f && direction.second == 0.0f) break;
        if (step > 0 && direction != heading) route.emplace_back(x, y);
        heading = direction;
        x += direction.first * cell;
        y += direction.second * cell;
        reaches_arrival = navigation.has_line_of_sight(x, y, arrival_x, arrival_y);
    }
    if (route.back() != std::pair<float, float>{x, y}) {
        // Where the walk ends is a turn unless the last leg already points
        // at the arrival point.
        const float cross = heading.first * (arrival_y - y) - heading.second * (arrival_x - x);
        if (!reaches_arrival || std::abs(cross) > 0.01f * cell) route.emplace_back(x, y);
    }
    if (reaches_arrival) route.emplace_back(arrival_x, arrival_y);
    return reaches_arrival && route.size() + 2 < MAX_ROUTE_POINTS;
}

bool Simulation::get_aircraft_approach_pose(EntityId entity, float& altitude, float& pitch, float& bank) const {
    const auto it = orders_.ferry_flights.find(entity);
    if (it == orders_.ferry_flights.end() || !it->second.approach || it->second.leaving) return false;
    const auto& pose = it->second.approach->pose;
    altitude = pose.altitude;
    pitch = pose.pitch;
    bank = pose.bank;
    return true;
}

float Simulation::get_unit_heading(EntityId entity) const {
    if (const auto it = orders_.ferry_flights.find(entity); it != orders_.ferry_flights.end() && it->second.approach && !it->second.leaving)
        return it->second.approach->pose.heading;
    if (const auto* steering = component_manager_.get_component<GroundSteering>(entity)) {
        return steering->heading;
    }
    if (const auto* velocity = component_manager_.get_component<Velocity>(entity);
        velocity && (std::abs(velocity->x) > 0.0001f || std::abs(velocity->y) > 0.0001f)) {
        return to_radians(mow::sim::atan2(to_fixed(velocity->x), to_fixed(velocity->y)));
    }
    return 0.0f;
}

bool Simulation::get_unit_off_road_state(EntityId entity, float& wear, float& distance,
                                          float& speed_multiplier) const {
    const auto* off_road = component_manager_.get_component<OffRoadWear>(entity);
    if (!off_road) return false;
    wear = off_road->accumulated;
    distance = off_road->distance_traveled;
    speed_multiplier = 1.0f - std::min(
        to_coord(get_off_road_settings().maximum_speed_penalty),
        wear * to_coord(get_off_road_settings().speed_penalty_per_wear));
    return true;
}

bool Simulation::get_unit_steering_state(EntityId entity, float& heading, float& desired_heading, float& speed) const {
    const auto* steering = component_manager_.get_component<GroundSteering>(entity);
    if (!steering) return false;
    heading = steering->heading;
    desired_heading = steering->desired_heading;
    speed = steering->current_speed;
    return true;
}

bool Simulation::get_unit_health(EntityId entity, float& current, float& max) {
    auto* health = component_manager_.get_component<Health>(entity);
    if (!health) return false;
    current = health->current;
    max = health->max;
    return true;
}

bool Simulation::get_unit_is_dead(EntityId entity) {
    auto* health = component_manager_.get_component<Health>(entity);
    return health ? health->is_dead : true;
}

bool Simulation::apply_damage(EntityId entity, float damage) {
    auto* health = component_manager_.get_component<Health>(entity);
    if (!health) return false;
    health->current -= damage;
    health->is_dead = health->current <= 0.0f;
    return true;
}

bool Simulation::get_unit_faction_id(EntityId entity, FactionId& faction_id) {
    auto* faction = component_manager_.get_component<Faction>(entity);
    if (!faction) return false;
    faction_id = faction->faction_id;
    return true;
}

void Simulation::destroy_unit(EntityId entity) {
    orders_.ferry_flights.erase(entity);
    orders_.air_orbits.erase(entity);
    if (!entity_manager_.destroy_entity(Entity(entity))) {
        return;
    }
    const auto* dead_health = component_manager_.get_component<Health>(entity);
    if (dead_health && (dead_health->is_dead || dead_health->current <= 0))
        record_combat_event(CombatEventKind::DESTROYED, entity);
    auto& production = production_manager_;
    production.production_lines().erase(entity);
    for (auto& [id, extractor] : production.extractors())
        if (extractor.storage_id == entity) extractor.active = false;
    combat_manager_.unregister_entity(entity);
    orders_.move_targets.erase(entity);
    orders_.queued_moves.erase(entity);
    orders_.patrol_orders.erase(entity);
    logistics_manager_.archive_intelligence(entity);
    logistics_manager_.remove_aircraft(entity);
    component_manager_.remove_entity(entity);
    spatial_grid_.remove(entity);
}

} // namespace rts

using namespace rts;
// Logistics API
extern "C" {
    void simulation_start() {
        get_simulation()->start();
    }

    void simulation_stop() {
        get_simulation()->stop();
    }

    void simulation_reset() {
        get_simulation()->reset();
    }

    // One tick, for the C API tests; frame time is the bridge's (src/bridge/frame_clock.hpp).
    void simulation_step() {
        get_simulation()->step();
    }

    int simulation_create_unit(float x, float y) {
        Entity entity = get_simulation()->create_unit(x, y);
        return static_cast<int>(entity.id);
    }

    void simulation_move_unit(int entity_id, float x, float y) {
        get_simulation()->move_unit(static_cast<EntityId>(entity_id), x, y);
    }

    void simulation_move_units_formation(
        const int32_t* entity_ids,
        int entity_count,
        float center_x,
        float center_y,
        float spacing) {
        if (!entity_ids || entity_count <= 0 || entity_count > 100000) {
            return;
        }

        std::vector<EntityId> entities;
        entities.reserve(static_cast<std::size_t>(entity_count));
        for (int index = 0; index < entity_count; ++index) {
            if (entity_ids[index] >= 0) {
                entities.push_back(static_cast<EntityId>(entity_ids[index]));
            }
        }
        get_simulation()->move_units_formation(entities, center_x, center_y, spacing);
    }

    void simulation_destroy_unit(int entity_id) {
        get_simulation()->destroy_unit(static_cast<EntityId>(entity_id));
    }

    int simulation_entity_count() {
        return static_cast<int>(get_simulation()->entity_count());
    }

    float simulation_get_unit_x(int entity_id) {
        return get_simulation()->get_unit_x(static_cast<EntityId>(entity_id));
    }

    float simulation_get_unit_y(int entity_id) {
        return get_simulation()->get_unit_y(static_cast<EntityId>(entity_id));
    }

    int simulation_has_unit_move_target(int entity_id) {
        return get_simulation()->has_move_target(static_cast<EntityId>(entity_id)) ? 1 : 0;
    }

    int simulation_get_unit_route(int entity_id, int player_id, float* points_xy, int point_capacity) {
        if (!points_xy || entity_id <= 0 || point_capacity <= 0 || player_id < 0 || player_id > 2) return 0;
        rts::Simulation* sim = get_simulation();
        const auto entity = static_cast<EntityId>(entity_id);
        const auto* faction = sim->component_manager().get_component<Faction>(entity);
        if (!faction || faction->faction_id != static_cast<rts::FactionId>(player_id)) return 0;
        std::vector<std::pair<float, float>> route;
        if (!sim->get_unit_route(entity, route)) return 0;
        const int count = std::min(static_cast<int>(route.size()), point_capacity);
        for (int index = 0; index < count; ++index) {
            points_xy[index * 2] = route[static_cast<std::size_t>(index)].first;
            points_xy[index * 2 + 1] = route[static_cast<std::size_t>(index)].second;
        }
        return count;
    }

    int simulation_get_unit_waypoints(int entity_id, int player_id, float* points_xy, int point_capacity) {
        if (!points_xy || entity_id <= 0 || point_capacity <= 0 || player_id < 0 || player_id > 2) return 0;
        rts::Simulation* sim = get_simulation();
        const auto entity = static_cast<EntityId>(entity_id);
        const auto* faction = sim->component_manager().get_component<Faction>(entity);
        if (!faction || faction->faction_id != static_cast<rts::FactionId>(player_id)) return 0;
        const auto waypoints = sim->get_unit_waypoints(entity);
        const int count = std::min(static_cast<int>(waypoints.size()), point_capacity);
        for (int index = 0; index < count; ++index) {
            points_xy[index * 2] = waypoints[static_cast<std::size_t>(index)].first;
            points_xy[index * 2 + 1] = waypoints[static_cast<std::size_t>(index)].second;
        }
        return count;
    }

    int simulation_get_unit_headings(const int32_t* entity_ids, int entity_count, float* headings, int heading_capacity) {
        if (!entity_ids || !headings || entity_count < 0 || entity_count > 100000 || heading_capacity < entity_count) return 0;
        for (int index = 0; index < entity_count; ++index) {
            headings[index] = get_simulation()->get_unit_heading(static_cast<EntityId>(entity_ids[index]));
        }
        return entity_count;
    }

    int simulation_get_unit_steering_state(int entity_id, float* heading, float* desired_heading, float* speed) {
        if (!heading || !desired_heading || !speed) return 0;
        return get_simulation()->get_unit_steering_state(
            static_cast<EntityId>(entity_id), *heading, *desired_heading, *speed
        ) ? 1 : 0;
    }

    int simulation_get_unit_off_road_state(int entity_id, float* wear, float* distance, float* speed_multiplier) {
        if (!wear || !distance || !speed_multiplier) return 0;
        return get_simulation()->get_unit_off_road_state(
            static_cast<EntityId>(entity_id), *wear, *distance, *speed_multiplier) ? 1 : 0;
    }

    int simulation_get_unit_health(int entity_id, float* current, float* max) {
        if (!current || !max) return 0;
        float c, m;
        if (!get_simulation()->get_unit_health(static_cast<EntityId>(entity_id), c, m)) {
            return 0;
        }
        *current = c;
        *max = m;
        return 1;
    }

    int simulation_get_unit_is_dead(int entity_id) {
        return get_simulation()->get_unit_is_dead(static_cast<EntityId>(entity_id)) ? 1 : 0;
    }

    int simulation_get_unit_positions(
        const int32_t* entity_ids,
        int entity_count,
        float* positions_xy,
        int position_capacity) {
        if (!entity_ids || !positions_xy || entity_count < 0 || entity_count > 100000 ||
            position_capacity < entity_count * 2) {
            return 0;
        }

        for (int index = 0; index < entity_count; ++index) {
            positions_xy[index * 2] = get_simulation()->get_unit_x(static_cast<EntityId>(entity_ids[index]));
            positions_xy[index * 2 + 1] = get_simulation()->get_unit_y(static_cast<EntityId>(entity_ids[index]));
        }
        return entity_count;
    }

    void simulation_logistics_add_airbase(int airbase_id, float x, float y, int capacity) {
        Airbase airbase{};
        airbase.x = x;
        airbase.y = y;
        airbase.runway_capacity = capacity;
        airbase.current_fuel = 1000.0f;
        airbase.max_fuel = 5000.0f;
        get_simulation()->logistics_manager().add_airbase(airbase_id, airbase);
    }

    void simulation_logistics_add_carrier(int carrier_id, float x, float y, int deck_capacity) {
        Carrier carrier{};
        carrier.tier = Carrier::Tier::T1_LIGHT;
        carrier.x = x;
        carrier.y = y;
        carrier.runway_capacity = 1;
        carrier.refuel_rate = 100;
        carrier.rearm_rate = 20;
        carrier.max_fuel = 5000.0f;
        carrier.current_fuel = carrier.max_fuel;
        carrier.max_munitions = 1000.0f;
        carrier.current_munitions = carrier.max_munitions;
        carrier.runway_usable = true;
        carrier.deck_capacity = deck_capacity;
        carrier.speed = 0.0f;
        carrier.max_speed = 30.0f;
        get_simulation()->logistics_manager().add_carrier(carrier_id, carrier);
    }

    void simulation_logistics_update_intelligence(int entity_id, float x, float y, int tick) {
        get_simulation()->logistics_manager().update_intelligence(entity_id, x, y, tick);
    }

    void simulation_logistics_update_all(float delta_ms) {
        get_simulation()->logistics_manager().update_all(delta_ms);
    }

    void simulation_logistics_add_aircraft(int aircraft_id, float x, float y, float fuel) {
        get_simulation()->logistics_manager().add_aircraft(aircraft_id, x, y, fuel);
    }

    void simulation_logistics_add_naval_vessel(int vessel_id, float x, float y, float fuel) {
        get_simulation()->logistics_manager().add_naval_vessel(vessel_id, x, y, fuel);
    }

    void simulation_logistics_add_naval_base(int base_id, float x, float y, float max_recovery_distance) {
        get_simulation()->logistics_manager().add_naval_base(base_id, x, y, max_recovery_distance);
    }

    void simulation_logistics_resupply_naval_vessel(int vessel_id, float amount) {
        get_simulation()->logistics_manager().resupply_naval_vessel(vessel_id, amount);
    }

    void simulation_combat_spawn_projectile(int entity_id, float target_x, float target_y) {
        auto& manager = get_simulation()->combat_manager();
        auto* weapon = get_simulation()->component_manager().get_component<Weapon>(static_cast<EntityId>(entity_id));
        if (!weapon) return;
        
        auto* pos = get_simulation()->component_manager().get_component<Position>(static_cast<EntityId>(entity_id));
        if (!pos) return;
        
        float dx = target_x - pos->x;
        float dy = target_y - pos->y;
        float speed = weapon->projectile_speed;
        float damage = weapon->damage;
        float aoe_radius = weapon->aoe_radius;
        
        auto* faction = get_simulation()->component_manager().get_component<Faction>(static_cast<EntityId>(entity_id));
        FactionId faction_id = faction ? faction->faction_id : FactionId::ELITE_PRECISION;
        
        manager.projectile_manager().spawn(pos->x, pos->y, dx, dy, speed, damage, aoe_radius, 5.0f, faction_id,
                                           weapon->hits_ground, weapon->hits_air, weapon->max_target_altitude);
    }
    
    void simulation_set_unit_faction(int entity_id, int faction_id) {
        get_simulation()->set_unit_faction(static_cast<EntityId>(entity_id), static_cast<FactionId>(faction_id));
    }
}

extern "C" {
    void logistics_add_airbase(int airbase_id, float x, float y, int capacity) {
        simulation_logistics_add_airbase(airbase_id, x, y, capacity);
    }

    void logistics_add_carrier(int carrier_id, float x, float y, int deck_capacity) {
        simulation_logistics_add_carrier(carrier_id, x, y, deck_capacity);
    }

    void logistics_update_intelligence(int entity_id, float x, float y, int tick) {
        simulation_logistics_update_intelligence(entity_id, x, y, tick);
    }

    void logistics_update_all(float delta_ms) {
        simulation_logistics_update_all(delta_ms);
    }

    void logistics_add_aircraft(int aircraft_id, float x, float y, float fuel) {
        simulation_logistics_add_aircraft(aircraft_id, x, y, fuel);
    }

    void logistics_add_naval_vessel(int vessel_id, float x, float y, float fuel) {
        simulation_logistics_add_naval_vessel(vessel_id, x, y, fuel);
    }

    void logistics_add_naval_base(int base_id, float x, float y, float max_recovery_distance) {
        simulation_logistics_add_naval_base(base_id, x, y, max_recovery_distance);
    }

    void logistics_resupply_naval_vessel(int vessel_id, float amount) {
        simulation_logistics_resupply_naval_vessel(vessel_id, amount);
    }

    void combat_spawn_projectile(int entity_id, float target_x, float target_y) {
        simulation_combat_spawn_projectile(entity_id, target_x, target_y);
    }

    void economy_add_resource_node(int node_id, float x, float y, float amount, int type) {
        rts::ResourceNode node{};
        node.x = x;
        node.y = y;
        node.amount = amount;
        node.max_amount = amount;
        node.depleted = false;
        
        switch (type) {
            case 0: node.type = rts::ResourceNode::Type::METAL; break;
            case 1: node.type = rts::ResourceNode::Type::ENERGY; break;
            default: return;
        }
        
        get_simulation()->production_manager().add_resource_node(static_cast<EntityId>(node_id), node);
    }

    void economy_add_extractor(int extractor_id, float x, float y, int node_id, float extraction_rate) {
        rts::Extractor extractor{};
        extractor.x = x;
        extractor.y = y;
        extractor.resource_node_id = static_cast<EntityId>(node_id);
        extractor.extraction_rate = extraction_rate;
        extractor.last_extraction_tick = 0.0f;
        extractor.active = true;
        
        get_simulation()->production_manager().extractors()[static_cast<EntityId>(extractor_id)] = extractor;
    }

    void economy_add_storage(int storage_id, float x, float y, float metal_capacity, float energy_capacity) {
        rts::Storage storage{};
        storage.x = x;
        storage.y = y;
        storage.metal_capacity = metal_capacity;
        storage.energy_capacity = energy_capacity;
        storage.metal_storage = 0.0f;
        storage.energy_storage = 0.0f;
        
        get_simulation()->production_manager().add_storage(static_cast<EntityId>(storage_id), storage);
    }

    void economy_add_tactical_storage(int storage_id, float x, float y, float materials_capacity,
                                      float fuel_capacity, float power_generation_mw, float power_demand_mw) {
        if (!std::isfinite(materials_capacity) || !std::isfinite(fuel_capacity) ||
            materials_capacity < 0.0f || fuel_capacity < 0.0f) return;
        rts::Storage storage{};
        storage.x = x; storage.y = y;
        storage.tactical.materials = {0.0f, materials_capacity, 0.0f};
        storage.tactical.fuel = {0.0f, fuel_capacity};
        storage.tactical.power = {power_generation_mw, power_demand_mw};
        get_simulation()->production_manager().add_storage(static_cast<EntityId>(storage_id), storage);
        auto* resources = get_simulation()->production_manager().tactical_resources(static_cast<EntityId>(storage_id));
        if (resources) *resources = storage.tactical;
    }

    void economy_add_production_line(int line_id, int storage_id, float build_speed_metal, float build_speed_energy, int max_jobs) {
        rts::ProductionLine line{};
        line.storage_id = static_cast<EntityId>(storage_id);
        line.build_speed_metal = build_speed_metal;
        line.build_speed_energy = build_speed_energy;
        line.active_jobs = 0;
        line.max_jobs = max_jobs;
        
        get_simulation()->production_manager().add_production_line(static_cast<EntityId>(line_id), line);
    }

    void economy_enqueue_construction(int line_id, int entity_id, int type, float metal_cost, float energy_cost, float metal_per_tick, float energy_per_tick) {
        rts::ConstructionQueueEntry entry{};
        entry.entity_id = static_cast<EntityId>(entity_id);
        entry.build_progress = 0.0f;
        entry.total_cost_metal = metal_cost;
        entry.total_cost_energy = energy_cost;
        entry.metal_per_tick = metal_per_tick;
        entry.energy_per_tick = energy_per_tick;
        entry.completed = false;
        
        switch (type) {
            case 0: entry.type = rts::ConstructionQueueEntry::Type::BUILDING; break;
            case 1: entry.type = rts::ConstructionQueueEntry::Type::UNIT; break;
            default: return;
        }
        
        get_simulation()->production_manager().add_to_queue(static_cast<EntityId>(line_id), entry);
    }

    void economy_update_all(float delta_ms) {
        get_simulation()->update_economy(delta_ms);
    }
}

extern "C" {
    // Faction extern "C" wrappers
    void simulation_initialize_faction(int faction_id, float x, float y) {
        rts::Simulation* sim = get_simulation();
        sim->initialize_faction(static_cast<rts::FactionId>(faction_id), x, y);
    }
    
    int simulation_create_unit_with_type(float x, float y, int unit_type, int faction_id) {
        rts::Simulation* sim = get_simulation();
        return sim->create_unit_with_type(x, y, static_cast<rts::UnitType>(unit_type), static_cast<rts::FactionId>(faction_id));
    }
    
    int simulation_issue_move_commands(const int32_t* entity_ids, int entity_count, int player_id, float center_x, float center_y, float spacing, int queued) {
        rts::Simulation* sim = get_simulation();
        if (!entity_ids || entity_count <= 0 || entity_count > static_cast<int>(MAX_COMMANDS_PER_TICK) || player_id < 0 || player_id > 2) {
            return 0;
        }
        std::vector<rts::EntityId> entities;
        entities.reserve(static_cast<std::size_t>(entity_count));
        for (int index = 0; index < entity_count; ++index) {
            if (entity_ids[index] <= 0) return 0;
            entities.push_back(rts::EntityId{static_cast<uint32_t>(entity_ids[index])});
        }
        size_t result = sim->issue_move_commands(entities, static_cast<rts::FactionId>(player_id), center_x, center_y, spacing, queued != 0);
        return static_cast<int>(result);
    }
    
    int simulation_issue_stop_commands(const int32_t* entity_ids, int entity_count, int player_id) {
        rts::Simulation* sim = get_simulation();
        if (!entity_ids || entity_count <= 0 || entity_count > static_cast<int>(MAX_COMMANDS_PER_TICK) || player_id < 0 || player_id > 2) {
            return 0;
        }
        std::vector<rts::EntityId> entities;
        entities.reserve(static_cast<std::size_t>(entity_count));
        for (int index = 0; index < entity_count; ++index) {
            if (entity_ids[index] <= 0) return 0;
            entities.push_back(rts::EntityId{static_cast<uint32_t>(entity_ids[index])});
        }
        size_t result = sim->issue_stop_commands(entities, static_cast<rts::FactionId>(player_id));
        return static_cast<int>(result);
    }
    
    int simulation_issue_attack_commands(const int32_t* entity_ids, int entity_count, int player_id, int64_t target_entity_id) {
        rts::Simulation* sim = get_simulation();
        if (target_entity_id <= 0 || target_entity_id > std::numeric_limits<uint32_t>::max()) return 0;
        if (!entity_ids || entity_count <= 0 || entity_count > static_cast<int>(MAX_COMMANDS_PER_TICK) || player_id < 0 || player_id > 2) {
            return 0;
        }
        std::vector<rts::EntityId> entities;
        entities.reserve(static_cast<std::size_t>(entity_count));
        for (int index = 0; index < entity_count; ++index) {
            if (entity_ids[index] <= 0) return 0;
            entities.push_back(rts::EntityId{static_cast<uint32_t>(entity_ids[index])});
        }
        size_t result = sim->issue_attack_commands(entities, static_cast<rts::FactionId>(player_id), rts::EntityId{static_cast<uint32_t>(target_entity_id)});
        return static_cast<int>(result);
    }
    
    int simulation_issue_patrol_commands(const int32_t* entity_ids, int entity_count, int player_id, float x, float y) {
        rts::Simulation* sim = get_simulation();
        if (!entity_ids || entity_count <= 0 || entity_count > static_cast<int>(MAX_COMMANDS_PER_TICK) || player_id < 0 || player_id > 2) {
            return 0;
        }
        std::vector<rts::EntityId> entities;
        entities.reserve(static_cast<std::size_t>(entity_count));
        for (int index = 0; index < entity_count; ++index) {
            if (entity_ids[index] <= 0) return 0;
            entities.push_back(rts::EntityId{static_cast<uint32_t>(entity_ids[index])});
        }
        size_t result = sim->issue_patrol_commands(entities, static_cast<rts::FactionId>(player_id), x, y);
        return static_cast<int>(result);
    }
    
    int simulation_issue_return_commands(const int32_t* entity_ids, int entity_count, int player_id) {
        rts::Simulation* sim = get_simulation();
        if (!entity_ids || entity_count <= 0 || entity_count > static_cast<int>(MAX_COMMANDS_PER_TICK) || player_id < 0 || player_id > 2) {
            return 0;
        }
        std::vector<rts::EntityId> entities;
        entities.reserve(static_cast<std::size_t>(entity_count));
        for (int index = 0; index < entity_count; ++index) {
            if (entity_ids[index] <= 0) return 0;
            entities.push_back(rts::EntityId{static_cast<uint32_t>(entity_ids[index])});
        }
        size_t result = sim->issue_return_commands(entities, static_cast<rts::FactionId>(player_id));
        return static_cast<int>(result);
    }
    
    int simulation_issue_build_commands(const int32_t* entity_ids, int entity_count, int player_id, float x, float y, int64_t unit_type) {
        rts::Simulation* sim = get_simulation();
        if (!entity_ids || entity_count <= 0 || entity_count > static_cast<int>(MAX_COMMANDS_PER_TICK) || player_id < 0 || player_id > 2) {
            return 0;
        }
        std::vector<rts::EntityId> entities;
        entities.reserve(static_cast<std::size_t>(entity_count));
        for (int index = 0; index < entity_count; ++index) {
            if (entity_ids[index] <= 0) return 0;
            entities.push_back(rts::EntityId{static_cast<uint32_t>(entity_ids[index])});
        }
        size_t result = sim->issue_build_commands(entities, static_cast<rts::FactionId>(player_id), x, y, unit_type);
        return static_cast<int>(result);
    }
    
    int simulation_issue_harvest_commands(const int32_t* entity_ids, int entity_count, int player_id, float x, float y) {
        rts::Simulation* sim = get_simulation();
        if (!entity_ids || entity_count <= 0 || entity_count > static_cast<int>(MAX_COMMANDS_PER_TICK) || player_id < 0 || player_id > 2) {
            return 0;
        }
        std::vector<rts::EntityId> entities;
        entities.reserve(static_cast<std::size_t>(entity_count));
        for (int index = 0; index < entity_count; ++index) {
            if (entity_ids[index] <= 0) return 0;
            entities.push_back(rts::EntityId{static_cast<uint32_t>(entity_ids[index])});
        }
        size_t result = sim->issue_harvest_commands(entities, static_cast<rts::FactionId>(player_id), x, y);
        return static_cast<int>(result);
    }
    
    int simulation_issue_defend_commands(const int32_t* entity_ids, int entity_count, int player_id, float x, float y) {
        rts::Simulation* sim = get_simulation();
        if (!entity_ids || entity_count <= 0 || entity_count > static_cast<int>(MAX_COMMANDS_PER_TICK) || player_id < 0 || player_id > 2) {
            return 0;
        }
        std::vector<rts::EntityId> entities;
        entities.reserve(static_cast<std::size_t>(entity_count));
        for (int index = 0; index < entity_count; ++index) {
            if (entity_ids[index] <= 0) return 0;
            entities.push_back(rts::EntityId{static_cast<uint32_t>(entity_ids[index])});
        }
        size_t result = sim->issue_defend_commands(entities, static_cast<rts::FactionId>(player_id), x, y);
        return static_cast<int>(result);
    }

    int simulation_issue_install_commands(const int32_t* entity_ids, int entity_count, int player_id, float x, float y, int installation_type) {
        rts::Simulation* sim = get_simulation();
        if (!entity_ids || entity_count <= 0 || entity_count > static_cast<int>(MAX_COMMANDS_PER_TICK) || player_id < 0 || player_id > 2) return 0;
        std::vector<rts::EntityId> entities;
        entities.reserve(static_cast<std::size_t>(entity_count));
        for (int index = 0; index < entity_count; ++index) {
            if (entity_ids[index] <= 0) return 0;
            entities.push_back(rts::EntityId{static_cast<uint32_t>(entity_ids[index])});
        }
        if (installation_type != static_cast<int>(rts::InstallationType::FORWARD_OPERATING_BASE)) return 0;
        return static_cast<int>(sim->issue_install_commands(entities, static_cast<rts::FactionId>(player_id), x, y,
            static_cast<rts::InstallationType>(installation_type)));
    }
    
    int simulation_issue_requisition_commands(const int32_t* entity_ids, int entity_count, int player_id, float x, float y, int unit_type) {
        rts::Simulation* sim = get_simulation();
        if (!entity_ids || entity_count <= 0 || entity_count > static_cast<int>(MAX_COMMANDS_PER_TICK) || player_id < 0 || player_id > 2) return 0;
        std::vector<rts::EntityId> entities;
        entities.reserve(static_cast<std::size_t>(entity_count));
        for (int index = 0; index < entity_count; ++index) {
            if (entity_ids[index] <= 0) return 0;
            entities.push_back(rts::EntityId{static_cast<uint32_t>(entity_ids[index])});
        }
        return static_cast<int>(sim->issue_requisition_commands(entities, static_cast<rts::FactionId>(player_id), x, y,
            static_cast<rts::UnitType>(unit_type)));
    }
}

// ===== Faction Initialization (inside namespace rts) =====

namespace rts {

void Simulation::configure_world_size(float width, float height) {
    if (!std::isfinite(width) || !std::isfinite(height) || width < 1.0f || height < 1.0f) {
        return;
    }
    world_width_ = width;
    world_height_ = height;

    command_position_scale_ = std::max(width, height) > 327.0f ? 1.0f : INPUT_COMMAND_POSITION_SCALE;

    // Keep navigation bounded at the same 320x320 strategic resolution as the
    // authored heightmap. A 40 km theater therefore uses 125 m cells instead
    // of attempting to allocate a 40,000 x 40,000 one-meter grid.
    constexpr float NAVIGATION_RESOLUTION = 320.0f;
    const float cell_size = std::max(1.0f, std::max(width, height) / NAVIGATION_RESOLUTION);
    const auto grid_width = static_cast<int>(std::ceil(width / cell_size));
    const auto grid_height = static_cast<int>(std::ceil(height / cell_size));
    terrain_.set_world_bounds(width, height);
    pathfinding_ = Pathfinding{grid_width, grid_height, cell_size, -width * 0.5f, -height * 0.5f};
    naval_pathfinding_ = Pathfinding{grid_width, grid_height, cell_size, -width * 0.5f, -height * 0.5f};
    air_pathfinding_ = Pathfinding{grid_width, grid_height, cell_size, -width * 0.5f, -height * 0.5f};
}

void Simulation::configure_theater_landmasses(
    float first_center_x, float first_center_y, float first_width, float first_height,
    float second_center_x, float second_center_y, float second_width, float second_height) {
    auto inside = [](float x, float y, float cx, float cy, float width, float height) {
        return std::abs(x - cx) <= width * 0.5f && std::abs(y - cy) <= height * 0.5f;
    };
    for (int y = 0; y < 320; ++y) {
        for (int x = 0; x < 320; ++x) {
            const float world_x = pathfinding_.to_world_x(x);
            const float world_y = pathfinding_.to_world_y(y);
            const bool land = inside(world_x, world_y, first_center_x, first_center_y, first_width, first_height) ||
                inside(world_x, world_y, second_center_x, second_center_y, second_width, second_height);
            pathfinding_.set_cell(x, y, land);
            naval_pathfinding_.set_cell(x, y, !land);
        }
    }
    theater_water_rules_enabled_ = true;
}

bool Simulation::is_land_position(float x, float y) const {
    if (!std::isfinite(x) || !std::isfinite(y)) return false;
    if (!theater_water_rules_enabled_) return true;
    return pathfinding_.is_walkable(pathfinding_.to_grid_x(x), pathfinding_.to_grid_y(y));
}

void Simulation::block_civilian_area(float x, float y, float radius) {
    if (!is_land_position(x, y)) return;
    pathfinding_.block_world_area(x, y, radius);
}

bool Simulation::site_claimed(float x, float y, float half_x, float half_y) const {
    // Levelling moves whole height cells, so keep one cell of clearance from
    // ground another structure already stands on.
    const float margin = pathfinding_.cell_size();
    for (const auto& claim : site_claims_) {
        if (std::abs(claim.x - x) < claim.half_x + half_x + margin &&
            std::abs(claim.y - y) < claim.half_y + half_y + margin) {
            return true;
        }
    }
    return false;
}

bool Simulation::command_post_site_claimed(float x, float y, float half_x, float half_y) const {
    for (size_t index = 0; index < FACTION_COUNT; ++index) {
        const EntityId base = production_manager_.faction_line(static_cast<FactionId>(index));
        if (base == INVALID_ENTITY || !entity_manager_.is_alive(base)) continue;
        if (std::abs(get_unit_x(base) - x) < kCommandPostFootprintX * 0.5f + half_x &&
            std::abs(get_unit_y(base) - y) < kCommandPostFootprintY * 0.5f + half_y) {
            return true;
        }
    }
    return false;
}

StructureSite Simulation::assess_structure_site(uint8_t structure_type, float x, float y, bool check_command_post, bool check_site_claims) const {
    StructureSite site{};
    const StructureSiteRules rules = structure_site_rules(structure_type);
    if (rules.footprint_x <= 0.0f || !std::isfinite(x) || !std::isfinite(y)) return site;

    const float half_x = rules.footprint_x * 0.5f;
    const float half_y = rules.footprint_y * 0.5f;
    if ((check_site_claims && site_claimed(x, y, half_x, half_y)) ||
        (check_command_post && command_post_site_claimed(x, y, half_x, half_y))) return site;
    const float sample_x = rules.footprint_x / 4.0f;
    const float sample_y = rules.footprint_y / 4.0f;
    float heights[5][5]{};
    float total_height = 0.0f;
    for (int row = 0; row < 5; ++row) {
        for (int column = 0; column < 5; ++column) {
            const float sample_world_x = x - half_x + sample_x * static_cast<float>(column);
            const float sample_world_y = y - half_y + sample_y * static_cast<float>(row);
            const bool inside_world = sample_world_x >= pathfinding_.min_world_x_center() - pathfinding_.cell_size() * 0.5f &&
                sample_world_x <= pathfinding_.max_world_x_center() + pathfinding_.cell_size() * 0.5f &&
                sample_world_y >= pathfinding_.min_world_y_center() - pathfinding_.cell_size() * 0.5f &&
                sample_world_y <= pathfinding_.max_world_y_center() + pathfinding_.cell_size() * 0.5f;
            if (!inside_world) return site;
            if (!is_land_position(sample_world_x, sample_world_y)) return site;
            heights[row][column] = terrain_.height_at(sample_world_x, sample_world_y);
            total_height += heights[row][column];
        }
    }

    float minimum_height = heights[0][0];
    float maximum_height = heights[0][0];
    float maximum_slope = 0.0f;
    for (int row = 0; row < 5; ++row) {
        for (int column = 0; column < 5; ++column) {
            minimum_height = std::min(minimum_height, heights[row][column]);
            maximum_height = std::max(maximum_height, heights[row][column]);
            if (column > 0) {
                maximum_slope = std::max(maximum_slope,
                    std::abs(heights[row][column] - heights[row][column - 1]) / sample_x);
            }
            if (row > 0) {
                maximum_slope = std::max(maximum_slope,
                    std::abs(heights[row][column] - heights[row - 1][column]) / sample_y);
            }
        }
    }
    const float height_variation = maximum_height - minimum_height;
    site.pad_height = total_height / 25.0f;
    if (maximum_slope <= rules.direct_slope && height_variation <= rules.direct_height_variation) {
        site.buildable = true;
        return site;
    }
    if (maximum_slope > rules.earthworks_slope || height_variation > rules.earthworks_height_variation) {
        return site;
    }
    float total_depth = 0.0f;
    for (int row = 0; row < 5; ++row) {
        for (int column = 0; column < 5; ++column) {
            total_depth += std::abs(heights[row][column] - site.pad_height);
        }
    }
    const float mean_depth = total_depth / 25.0f;
    site.buildable = true;
    site.earthworks = true;
    site.material = kEarthworksBaseMaterial + mean_depth * rules.earthworks_material_per_meter;
    site.fuel = kEarthworksBaseFuel + mean_depth * rules.earthworks_fuel_per_meter;
    site.seconds = earthworks_seconds(mean_depth);
    return site;
}

bool Simulation::validate_structure_placement(uint8_t structure_type, float x, float y) const {
    return assess_structure_site(structure_type, x, y).buildable;
}

bool Simulation::structure_site_claimed(uint8_t structure_type, float x, float y) const {
    const StructureSiteRules rules = structure_site_rules(structure_type);
    if (rules.footprint_x <= 0.0f || !std::isfinite(x) || !std::isfinite(y)) return false;
    const float half_x = rules.footprint_x * 0.5f;
    const float half_y = rules.footprint_y * 0.5f;
    return site_claimed(x, y, half_x, half_y) || command_post_site_claimed(x, y, half_x, half_y);
}

bool Simulation::queue_structure(EntityId line, FactionId faction, uint8_t structure_type, float x, float y) {
    const StructureSite site = assess_structure_site(structure_type, x, y);
    if (!site.buildable) return false;
    if (!production_manager_.can_queue_structure(line, faction, structure_type, site.material, site.fuel, site.earthworks ? 1 : 0)) {
        return false;
    }
    if (site.earthworks) {
        production_manager_.queue_earthworks(line, faction, structure_type, x, y, site.material, site.fuel, site.seconds);
    }
    production_manager_.queue_structure(line, faction, structure_type, x, y);
    const StructureSiteRules rules = structure_site_rules(structure_type);
    site_claims_.push_back({x, y, rules.footprint_x * 0.5f, rules.footprint_y * 0.5f, site.pad_height});
    return true;
}

bool Simulation::validate_engineer_placement(float x, float y) const {
    if (!std::isfinite(x) || !std::isfinite(y) || !is_land_position(x, y) ||
        !pathfinding_.is_walkable(pathfinding_.to_grid_x(x), pathfinding_.to_grid_y(y))) {
        return false;
    }

    // A construction unit needs one usable local building footprint. Requiring
    // valid road probes in both axes rejected otherwise healthy slopes and
    // made engineer spawning much stricter than normal play.
    const StructureSite site = assess_structure_site(0, x, y, false, false);
    return site.buildable && !site.earthworks;
}

bool Simulation::validate_road_placement(float start_x, float start_y, float end_x, float end_y) const {
    if (!std::isfinite(start_x) || !std::isfinite(start_y) ||
        !std::isfinite(end_x) || !std::isfinite(end_y)) return false;
    const auto length = motion::distance_between(start_x, start_y, end_x, end_y);
    if (length < pathfinding_.cell_size() || length > 12000.0f) return false;

    const int samples = std::max(2, static_cast<int>(std::ceil(length / (pathfinding_.cell_size() * 0.5f))));
    float previous_height = terrain_.height_at(start_x, start_y);
    for (int index = 0; index <= samples; ++index) {
        const float fraction = static_cast<float>(index) / static_cast<float>(samples);
        const float x = motion::along(start_x, end_x, fraction);
        const float y = motion::along(start_y, end_y, fraction);
        if (!is_land_position(x, y) ||
            !pathfinding_.is_walkable(pathfinding_.to_grid_x(x), pathfinding_.to_grid_y(y))) return false;
        const float height = terrain_.height_at(x, y);
        if (index > 0 && std::abs(height - previous_height) /
            (length / static_cast<float>(samples)) > 1.0f) return false;
        previous_height = height;
    }
    return true;
}

bool Simulation::add_public_road(float start_x, float start_y, float end_x, float end_y) {
    if (!std::isfinite(start_x) || !std::isfinite(start_y) || !std::isfinite(end_x) || !std::isfinite(end_y)) return false;
    const auto length = motion::distance_between(start_x, start_y, end_x, end_y);
    if (length < 50.0f || length > 20000.0f) return false;
    const int count = std::max(1, static_cast<int>(std::ceil(length / (pathfinding_.cell_size() * 0.5f))));
    for (int sample = 0; sample <= count; ++sample) {
        const float fraction = static_cast<float>(sample) / static_cast<float>(count);
        if (!is_land_position(start_x + (end_x - start_x) * fraction, start_y + (end_y - start_y) * fraction)) return false;
    }
    const float width = to_coord(get_road_settings().width);
    if (!road_network_.add_completed(start_x, start_y, end_x, end_y, width)) return false;
    apply_completed_road(road_network_.segments().back());
    return true;
}

bool Simulation::queue_road(EntityId engineer, FactionId owner, float start_x, float start_y,
                            float end_x, float end_y) {
    if (!entity_manager_.is_alive(engineer) ||
        component_manager_.get_component<GroundSteering>(engineer) == nullptr) return false;
    const auto* faction = component_manager_.get_component<Faction>(engineer);
    if (!faction || faction->faction_id != owner || !validate_road_placement(start_x, start_y, end_x, end_y)) return false;

    const auto length = motion::distance_between(start_x, start_y, end_x, end_y);
    const auto& road_settings = get_road_settings();
    if (!production_manager_.deduct_faction_resources(owner, to_coord(road_settings.material_cost), 0.0f)) return false;
    return road_network_.queue(
        engineer, owner, start_x, start_y, end_x, end_y,
        to_coord(road_settings.construction_time_base_seconds) + length * to_coord(road_settings.construction_time_per_meter));
}

void Simulation::evict_ground_units(float x, float y, float half_x, float half_y) {
    // block_world_rectangle also takes half a cell beyond the footprint.
    const float cell = pathfinding_.cell_size();
    const float reach_x = half_x + cell;
    const float reach_y = half_y + cell;
    const auto entities = component_manager_.entities_with<Position, GroundSteering>(entity_manager_.get_entities());
    for (const auto entity : entities) {
        if (component_manager_.get_component<Aircraft>(entity) || component_manager_.get_component<NavalVessel>(entity)) continue;
        auto* position = component_manager_.get_component<Position>(entity);
        if (!position || std::abs(position->x - x) > reach_x || std::abs(position->y - y) > reach_y) continue;
        if (pathfinding_.is_walkable(pathfinding_.to_grid_x(position->x), pathfinding_.to_grid_y(position->y))) continue;
        // Try the closest side first, then the others, stepping a little further
        // out each ring in case the edge itself is water or another building.
        struct Exit { float distance; float exit_x; float exit_y; };
        Exit exits[4] = {
            {x + reach_x - position->x, x + reach_x + cell, position->y},
            {position->x - (x - reach_x), x - reach_x - cell, position->y},
            {y + reach_y - position->y, position->x, y + reach_y + cell},
            {position->y - (y - reach_y), position->x, y - reach_y - cell},
        };
        std::sort(std::begin(exits), std::end(exits), [](const Exit& a, const Exit& b) { return a.distance < b.distance; });
        bool moved = false;
        for (int ring = 0; ring < 8 && !moved; ++ring) {
            for (const auto& exit : exits) {
                const float push = cell * static_cast<float>(ring);
                const float out_x = exit.exit_x + (exit.exit_x > x + reach_x ? push : exit.exit_x < x - reach_x ? -push : 0.0f);
                const float out_y = exit.exit_y + (exit.exit_y > y + reach_y ? push : exit.exit_y < y - reach_y ? -push : 0.0f);
                if (!pathfinding_.is_walkable(pathfinding_.to_grid_x(out_x), pathfinding_.to_grid_y(out_y))) continue;
                position->x = out_x;
                position->y = out_y;
                spatial_grid_.update(entity, out_x, out_y);
                if (auto* steering = component_manager_.get_component<GroundSteering>(entity)) steering->current_speed = 0.0f;
                moved = true;
                break;
            }
        }
    }
}

void Simulation::apply_completed_road(const RoadSegment& segment) {
    const Coord start_x = to_coord(segment.start_x), start_y = to_coord(segment.start_y);
    const Coord end_x = to_coord(segment.end_x), end_y = to_coord(segment.end_y);
    const Coord dx = end_x - start_x;
    const Coord dy = end_y - start_y;
    const auto length = motion::distance_between(start_x, start_y, end_x, end_y);
    const int samples = std::max(2, static_cast<int>(std::ceil(length / (pathfinding_.cell_size() * 0.5f))));
    const int cell_radius = std::max(0, static_cast<int>(std::ceil(to_coord(segment.width) / pathfinding_.cell_size())));
    for (int index = 0; index <= samples; ++index) {
        const float fraction = static_cast<float>(index) / static_cast<float>(samples);
        const Coord x = motion::along(start_x, end_x, fraction);
        const Coord y = motion::along(start_y, end_y, fraction);
        const int center_x = pathfinding_.to_grid_x(x);
        const int center_y = pathfinding_.to_grid_y(y);
        for (int row = center_y - cell_radius; row <= center_y + cell_radius; ++row) {
            for (int column = center_x - cell_radius; column <= center_x + cell_radius; ++column) {
                if (pathfinding_.is_walkable(column, row)) {
                    pathfinding_.set_traversal_cost(column, row, to_coord(get_road_settings().traversal_cost));
                }
            }
        }
    }
}

EntityId Simulation::create_faction_base(FactionId faction, float x, float y) {
    const auto data = get_faction_start_data().find(faction);
    if (data == get_faction_start_data().end() || !std::isfinite(x) || !std::isfinite(y) ||
        !pathfinding_.is_walkable(pathfinding_.to_grid_x(x), pathfinding_.to_grid_y(y)) ||
        production_manager_.faction_line(faction) != INVALID_ENTITY) return INVALID_ENTITY;
    const auto id = create_unit(x, y).id;
    set_unit_faction(id, faction);
    component_manager_.remove_component<Weapon>(id);
    component_manager_.add_component(id, UnitData{10, 40});
    component_manager_.add_component(id, Health{1500, 1500});
    const auto& start = data->second;
    production_manager_.add_storage(id, Storage{x, y, start.start_material, start.start_energy,
        10000, 10000});
    ProductionLine line{}; line.storage_id = id; line.max_jobs = 5;
    production_manager_.add_production_line(id, line);
    production_manager_.add_faction_production_line(faction, id);
    // Starting commanders do not generate resources. Economy comes from
    // territory sites claimed with harvest/extraction commands.
    return id;
}

void Simulation::initialize_faction(FactionId faction_id, float x, float y) {
    // Get faction start data
    const auto& faction_data = get_faction_start_data();
    auto it = faction_data.find(faction_id);
    if (it == faction_data.end()) {
        log_message("Unknown faction ID: %d\n", static_cast<int>(faction_id));
        return;
    }
    
    const auto& start_data = it->second;
    
    // Create storage for the faction
    int storage_id = static_cast<int>(faction_id) * 10000;
    rts::Storage storage{};
    storage.x = x;
    storage.y = y;
    storage.metal_storage = start_data.start_material;
    storage.energy_storage = start_data.start_energy;
    storage.metal_capacity = 10000.0f;
    storage.energy_capacity = 10000.0f;
    
    production_manager_.add_storage(static_cast<EntityId>(storage_id), storage);
    
    // Create production line for the faction
    int line_id = static_cast<int>(faction_id) * 10000 + 1;
    rts::ProductionLine line{};
    line.storage_id = static_cast<EntityId>(storage_id);
    line.build_speed_metal = 1.0f;
    line.build_speed_energy = 1.0f;
    line.active_jobs = 0;
    line.max_jobs = 5;
    
    production_manager_.add_production_line(static_cast<EntityId>(line_id), line);
    production_manager_.add_faction_production_line(faction_id, static_cast<EntityId>(line_id));
    
    
    // Spawn starting units
    for (size_t i = 0; i < start_data.start_units.size(); ++i) {
        const float offset_x = static_cast<float>((i * 7) % 20) - 10.0f;
        const float offset_y = static_cast<float>((i * 11) % 20) - 10.0f;
        create_unit_with_type(x + offset_x, y + offset_y, start_data.start_units[i], faction_id);
    }
}

int rts::Simulation::create_unit_with_type(float x, float y, rts::UnitType unit_type, rts::FactionId faction_id) {
    if (!std::isfinite(x) || !std::isfinite(y) || at_unit_cap(faction_id)) {
        return -1;
    }

    // Get unit prototype
    const auto& prototypes = get_unit_prototypes();
    auto proto_it = prototypes.find(unit_type);
    if (proto_it == prototypes.end()) {
        log_message("Unknown unit type: %d\n", static_cast<int>(unit_type));
        return -1;
    }

    const auto& proto = proto_it->second;
    if (proto.construction_unit && !validate_engineer_placement(x, y)) {
        return -1;
    }
    const auto& navigation = proto.is_naval ? naval_pathfinding_ : pathfinding_;
    const bool inside_theater = x >= navigation.min_world_x_center() - navigation.cell_size() &&
        x <= navigation.max_world_x_center() + navigation.cell_size() &&
        y >= navigation.min_world_y_center() - navigation.cell_size() &&
        y <= navigation.max_world_y_center() + navigation.cell_size();
    // Runway aircraft are ferried into the theater from an external airfield;
    // their initial off-map position is intentionally outside the land/naval
    // spawn masks and must not be treated as a water spawn.
    if (theater_water_rules_enabled_ && inside_theater && !proto.is_aircraft &&
        !navigation.is_walkable(navigation.to_grid_x(x), navigation.to_grid_y(y))) return -1;

    Entity entity = entity_manager_.create_entity();
    if (static_cast<size_t>(faction_id) < FACTION_COUNT) ++unit_counts_[static_cast<size_t>(faction_id)];
    
    float terrain_height = terrain_.height_at(x, y);
    Position pos = {x, y, terrain_height};
    // Newly spawned units must remain at their authored spawn point until an
    // authoritative command or autonomous system assigns a destination.
    Velocity vel{0.0f, 0.0f, 0.0f};
    Health hp = {proto.hp, proto.hp};
    
    Material mat = {100.0f, 1000.0f, 0.0f};
    
    Faction faction = {faction_id};
    
    const auto& weapon = proto.weapon;
    // A deterministic per-unit offset keeps an army from firing as one volley,
    // which would put every target search on the same tick.
    const float first_shot_delay = weapon.fire_rate * (0.25f + 0.75f * static_cast<float>(entity.id % 97u) / 96.0f);
    Weapon wep = {weapon.damage, weapon.range, weapon.fire_rate, 0.0f,
                  weapon.projectile_speed, weapon.lead_bias, weapon.aoe_radius, combat::reload_ticks(first_shot_delay),
                  weapon.hits_ground, weapon.hits_air, weapon.max_target_altitude};
    
    component_manager_.add_component(entity.id, pos);
    component_manager_.add_component(entity.id, vel);
    component_manager_.add_component(entity.id, hp);
    component_manager_.add_component(entity.id, mat);
    component_manager_.add_component(entity.id, faction);
    component_manager_.add_component(entity.id, wep);
    component_manager_.add_component(entity.id, UnitData{proto.speed, proto.view_range, static_cast<int>(unit_type), proto.intel_range, proto.flight_altitude});
    if (!proto.is_aircraft && !proto.is_naval) {
        component_manager_.add_component(entity.id, GroundSteering{
            0.0f, 0.0f, 0.0f,
            proto.steering_acceleration, proto.steering_deceleration,
            proto.steering_turn_rate, proto.steering_turn_rate_at_speed,
            proto.steering_minimum_turn_radius, proto.steering_max_reverse_speed,
            proto.steering_reverse_preference_threshold, proto.steering_response,
            proto.steering_maneuver_turn_rate,
            proto.steering_can_pivot_turn,
            proto.footprint_radius
        });
        component_manager_.add_component(entity.id, OffRoadWear{0.0f, 0.0f, unit_type});
    }

    // Territorial capabilities are authored with the unit prototype. Keep a
    // small compatibility fallback for older content files that predate the
    // optional capabilities array.
    if (!proto.capabilities.empty()) {
        for (const auto capability : proto.capabilities) {
            territorial_control_.assign_capability(entity, capability);
        }
    } else {
        territorial_control_.assign_capability(entity, SeizureCapability::SEIZURE);
        territorial_control_.assign_capability(entity, SeizureCapability::SECURE);
        territorial_control_.assign_capability(entity, SeizureCapability::DEFEND);
    }
    if (proto.is_naval) {
        component_manager_.add_component(entity.id, NavalVessel{x,y,proto.operational_energy,proto.operational_energy,proto.energy_consumption_rate,false});
    }
    if (proto.is_aircraft) {
        Aircraft aircraft{};
        aircraft.x = x;
        aircraft.y = y;
        aircraft.fuel = proto.operational_energy;
        aircraft.max_fuel = proto.operational_energy;
        aircraft.fuel_consumption_rate = proto.energy_consumption_rate;
        aircraft.material = proto.operational_material;
        aircraft.max_material = proto.operational_material;
        aircraft.material_consumption_rate = proto.material_consumption_rate;
        aircraft.ammunition = proto.payload;
        aircraft.max_ammunition = proto.payload;
        aircraft.cruise_speed = proto.speed;
        aircraft.airborne_time_ms = 0.0f;
        aircraft.max_airborne_time_ms = proto.max_airborne_time_seconds * 1000.0f;
        aircraft.range = proto.operational_range;
        aircraft.status = Aircraft::Status::ON_GROUND;
        aircraft.mission = Aircraft::Mission::REFUEL;
        aircraft.type = proto.requires_runway
            ? Aircraft::Type::CONVENTIONAL
            : Aircraft::Type::VTOL;
        aircraft.target_base = INVALID_ENTITY;
        aircraft.closest_recovery_facility = INVALID_ENTITY;
        aircraft.predicted_return_energy = std::numeric_limits<float>::infinity();
        aircraft.predicted_return_material = std::numeric_limits<float>::infinity();
        aircraft.predicted_return_time_ms = std::numeric_limits<float>::infinity();
        aircraft.safe_return = !proto.requires_runway;
        aircraft.queue_slot = -1;
        component_manager_.add_component(entity.id, aircraft);
    }
    
    spatial_grid_.insert(entity.id, x, y);
    
    return static_cast<int>(entity.id);
}

void rts::Simulation::set_unit_faction(EntityId entity, FactionId faction_id) {
    auto* faction = component_manager_.get_component<Faction>(entity);
    if (faction) {
        faction->faction_id = faction_id;
    }
}



void rts::Simulation::process_commands() {
    const auto local_commands = command_manager_.get_local_commands();
    command_manager_.clear_local_commands();
    for (size_t i = 0; i < local_commands.size();) {
        const auto& cmd = local_commands[i++];
        if (!validate_command(cmd, tick_)) continue;
        if (!retasks_recon_flight(cmd)) release_recon_flight(cmd.entity_id);
        drop_builds_on_new_order(cmd);
        if (network_ && network_->is_connected()) network_->send_command(cmd);
        command_log_.push_back(cmd);
        match_record_.add_command(cmd);
        if (retask_recon_flight(cmd)) continue;
        if (cmd.cmd_type == static_cast<uint8_t>(CommandType::MOVE) && cmd.extra > 0) {
            std::vector<EntityId> formation{cmd.entity_id};
            while (i < local_commands.size()) {
                const auto& next = local_commands[i];
                if (next.cmd_type != cmd.cmd_type || next.player_id != cmd.player_id ||
                    next.target_x != cmd.target_x || next.target_y != cmd.target_y || next.extra != cmd.extra) break;
                ++i;
                if (validate_command(next, tick_) && std::find(formation.begin(), formation.end(), next.entity_id) == formation.end()) {
                    if (network_ && network_->is_connected()) network_->send_command(next);
                    if (!retasks_recon_flight(next)) release_recon_flight(next.entity_id);
                    drop_builds_on_new_order(next);
                    command_log_.push_back(next);
                    match_record_.add_command(next);
                    // A recon plane in the group flies to the point itself, not in formation.
                    if (!retask_recon_flight(next)) formation.push_back(next.entity_id);
                }
            }
            move_units_formation(formation, static_cast<float>(cmd.target_x) / command_position_scale_,
                                 static_cast<float>(cmd.target_y) / command_position_scale_,
                                 (cmd.extra & ~MOVE_QUEUE_FLAG) / command_position_scale_,
                                 (cmd.extra & MOVE_QUEUE_FLAG) != 0);
        } else {
            process_command_internal(cmd);
        }
    }
}

void rts::Simulation::process_network_commands() {
    InputCommand cmd{};
    while (network_ && network_->receive_command(cmd)) {
        if (!validate_command(cmd, tick_)) continue;
        if (!retasks_recon_flight(cmd)) release_recon_flight(cmd.entity_id);
        command_log_.push_back(cmd);
        match_record_.add_command(cmd);
        process_command_internal(cmd);
    }
}

// A move order to a recon plane re-plots its flight: it flies straight to the
// new point and spends the rest of its time on station there. Returns whether
// the command was such an order (validate_command has already accepted it).
bool rts::Simulation::retasks_recon_flight(const InputCommand& cmd) const {
    if (cmd.cmd_type != static_cast<uint8_t>(CommandType::MOVE) || (cmd.extra & MOVE_QUEUE_FLAG) != 0) return false;
    const auto flight = orders_.recon_flights.find(static_cast<EntityId>(cmd.entity_id));
    return flight != orders_.recon_flights.end() && !flight->second.leaving;
}

bool rts::Simulation::retask_recon_flight(const InputCommand& cmd) {
    if (!retasks_recon_flight(cmd)) return false;
    const auto plane = static_cast<EntityId>(cmd.entity_id);
    const auto flight = orders_.recon_flights.find(plane);
    const float x = std::clamp(static_cast<float>(cmd.target_x) / command_position_scale_,
                               pathfinding_.min_world_x_center(), pathfinding_.max_world_x_center());
    const float y = std::clamp(static_cast<float>(cmd.target_y) / command_position_scale_,
                               pathfinding_.min_world_y_center(), pathfinding_.max_world_y_center());
    flight->second.x = x;
    flight->second.y = y;
    flight->second.on_station = false;
    flight->second.leg = 0;
    move_unit(plane, x, y);
    return true;
}

void rts::Simulation::process_command_internal(const InputCommand& cmd) {
    if (!validate_command(cmd, tick_)) return;
    if (retask_recon_flight(cmd)) return;
    switch (cmd.cmd_type) {
        case static_cast<uint8_t>(CommandType::MOVE): {
            if (auto* aircraft=component_manager_.get_component<Aircraft>(cmd.entity_id);
                aircraft && aircraft->status==Aircraft::Status::ON_GROUND) {
                if (aircraft->type==Aircraft::Type::VTOL) logistics_manager_.launch_vtol(cmd.entity_id);
                else logistics_manager_.queue_aircraft_for_takeoff(cmd.entity_id,
                    logistics_manager_.find_nearest_aircraft_recovery_facility(aircraft->x,aircraft->y,cmd.entity_id));
            }
            const float target_x = static_cast<float>(cmd.target_x) / command_position_scale_;
            const float target_y = static_cast<float>(cmd.target_y) / command_position_scale_;
            
            if ((cmd.extra & MOVE_QUEUE_FLAG) != 0) {
                queue_unit_move_with_route(static_cast<EntityId>(cmd.entity_id), target_x, target_y, target_x, target_y);
            } else if (cmd.extra != 0) {
                const float spacing = static_cast<float>(cmd.extra) / command_position_scale_;
                const float route_x = target_x + spacing;
                const float route_y = target_y + spacing;
                move_unit_with_route(static_cast<EntityId>(cmd.entity_id), target_x, target_y, route_x, route_y);
            } else {
                move_unit(static_cast<EntityId>(cmd.entity_id), target_x, target_y);
            }
            break;
        }
        case static_cast<uint8_t>(CommandType::ATTACK): {
            const float target_x = static_cast<float>(cmd.target_x) / command_position_scale_;
            const float target_y = static_cast<float>(cmd.target_y) / command_position_scale_;
            attack_unit(static_cast<EntityId>(cmd.entity_id), static_cast<EntityId>(cmd.extra));
            break;
        }
        case static_cast<uint8_t>(CommandType::STOP): {
            stop_unit(cmd.entity_id);
            break;
        }
        case static_cast<uint8_t>(CommandType::BUILD): {
            const float build_x = static_cast<float>(cmd.target_x) / command_position_scale_;
            const float build_y = static_cast<float>(cmd.target_y) / command_position_scale_;
            if (cmd.extra == FUEL_SHIPMENT_ORDER_FLAG) {
                if (const auto* owner = component_manager_.get_component<Faction>(cmd.entity_id)) request_fuel_shipment(owner->faction_id);
                break;
            }
            if (cmd.extra == (FUEL_SHIPMENT_ORDER_FLAG | SEA_DELIVERY_ORDER_FLAG)) {
                if (const auto* owner = component_manager_.get_component<Faction>(cmd.entity_id)) request_sea_fuel_shipment(owner->faction_id);
                break;
            }
            if ((cmd.extra & PARADROP_ORDER_FLAG) != 0) {
                const auto* owner = component_manager_.get_component<Faction>(cmd.entity_id);
                const int stick = static_cast<int>((cmd.extra >> PARADROP_COUNT_SHIFT) & 0xFFu);
                if (owner) order_paradrop(owner->faction_id, static_cast<UnitType>(cmd.extra & 0xFFu), build_x, build_y, stick == 0 ? 1 : stick);
                break;
            }
            if ((cmd.extra & NAVAL_ORDER_FLAG) != 0) {
                const auto* owner = component_manager_.get_component<Faction>(cmd.entity_id);
                if (owner) order_naval_unit(owner->faction_id, static_cast<UnitType>(cmd.extra & 0xFFu));
                break;
            }
            if ((cmd.extra & SEA_DELIVERY_ORDER_FLAG) != 0) {
                const auto* owner = component_manager_.get_component<Faction>(cmd.entity_id);
                if (owner) order_sea_delivery(owner->faction_id, static_cast<UnitType>(cmd.extra & 0xFFu), (cmd.extra >> 8) & 0xFFu);
                break;
            }
            if ((cmd.extra & (ROAD_DELIVERY_ORDER_FLAG | RAIL_DELIVERY_ORDER_FLAG)) != 0) {
                const auto* owner = component_manager_.get_component<Faction>(cmd.entity_id);
                if (owner) order_delivery_via(owner->faction_id, static_cast<UnitType>(cmd.extra & 0xFFu),
                    (cmd.extra & ROAD_DELIVERY_ORDER_FLAG) != 0 ? GroundTransport::ROAD : GroundTransport::RAIL);
                break;
            }
            if ((cmd.extra & STRUCTURE_ORDER_FLAG) != 0) {
                const auto* owner = component_manager_.get_component<Faction>(cmd.entity_id);
                if (owner) {
                    queue_structure(production_manager_.faction_line(owner->faction_id), owner->faction_id,
                                    static_cast<uint8_t>(cmd.extra & 0xFFu), build_x, build_y);
                }
                break;
            }
            const UnitType unit_type = static_cast<UnitType>(cmd.extra);
            build_structure(static_cast<EntityId>(cmd.entity_id), build_x, build_y, unit_type);
            break;
        }
        case static_cast<uint8_t>(CommandType::INSTALL): {
            const float install_x = static_cast<float>(cmd.target_x) / command_position_scale_;
            const float install_y = static_cast<float>(cmd.target_y) / command_position_scale_;
            const InstallationType installation_type = static_cast<InstallationType>(cmd.extra);
            install_fob(static_cast<EntityId>(cmd.entity_id), install_x, install_y, installation_type);
            break;
        }
        case static_cast<uint8_t>(CommandType::REQUISITION): {
            const float requisition_x = static_cast<float>(cmd.target_x) / command_position_scale_;
            const float requisition_y = static_cast<float>(cmd.target_y) / command_position_scale_;
            const UnitType unit_type = static_cast<UnitType>(cmd.extra);
            requisition_unit(static_cast<EntityId>(cmd.entity_id), requisition_x, requisition_y, unit_type);
            break;
        }
        case static_cast<uint8_t>(CommandType::ENGINEER_BUILD): {
            order_engineer_build(static_cast<EntityId>(cmd.entity_id), static_cast<uint16_t>(cmd.extra & 0xFFFFu),
                                 static_cast<Coord>(cmd.target_x) / command_position_scale_,
                                 static_cast<Coord>(cmd.target_y) / command_position_scale_,
                                 (cmd.extra & ENGINEER_BUILD_QUEUE_FLAG) != 0);
            break;
        }
        case static_cast<uint8_t>(CommandType::QUEUE_UNIT): {
            if (const auto* owner = component_manager_.get_component<Faction>(cmd.entity_id)) {
                order_unit(owner->faction_id, static_cast<UnitType>(cmd.extra),
                           static_cast<Coord>(cmd.target_x) / command_position_scale_,
                           static_cast<Coord>(cmd.target_y) / command_position_scale_);
            }
            break;
        }
        case static_cast<uint8_t>(CommandType::QUEUE_ROAD): {
            if (const auto* owner = component_manager_.get_component<Faction>(cmd.entity_id)) {
                queue_road(static_cast<EntityId>(cmd.entity_id), owner->faction_id,
                           static_cast<Coord>(cmd.target_x) / command_position_scale_,
                           static_cast<Coord>(cmd.target_y) / command_position_scale_,
                           static_cast<Coord>(static_cast<int16_t>(cmd.extra >> 16)) / command_position_scale_,
                           static_cast<Coord>(static_cast<int16_t>(cmd.extra & 0xFFFFu)) / command_position_scale_);
            }
            break;
        }
        case static_cast<uint8_t>(CommandType::DESTROY_SITE): {
            destroy_resource_site(static_cast<EntityId>(cmd.entity_id),
                                  static_cast<Coord>(cmd.target_x) / command_position_scale_,
                                  static_cast<Coord>(cmd.target_y) / command_position_scale_);
            break;
        }
        case static_cast<uint8_t>(CommandType::SELECT_REINFORCEMENT_ZONE): {
            if (const auto* owner = component_manager_.get_component<Faction>(cmd.entity_id)) {
                select_reinforcement_delivery_zone(owner->faction_id,
                                                   static_cast<Coord>(cmd.target_x) / command_position_scale_,
                                                   static_cast<Coord>(cmd.target_y) / command_position_scale_);
            }
            break;
        }
        case static_cast<uint8_t>(CommandType::REQUEST_REINFORCEMENT): {
            if (const auto* owner = component_manager_.get_component<Faction>(cmd.entity_id)) request_reinforcement_delivery(owner->faction_id);
            break;
        }
        case static_cast<uint8_t>(CommandType::HARVEST): {
            const float harvest_x = static_cast<float>(cmd.target_x) / command_position_scale_;
            const float harvest_y = static_cast<float>(cmd.target_y) / command_position_scale_;
            if ((cmd.extra & POWER_ORDER_FLAG) != 0) order_power_work(static_cast<EntityId>(cmd.entity_id), cmd.extra);
            else harvest_resource(static_cast<EntityId>(cmd.entity_id), harvest_x, harvest_y);
            break;
        }
        case static_cast<uint8_t>(CommandType::RETURN): {
            return_unit(static_cast<EntityId>(cmd.entity_id));
            break;
        }
        case static_cast<uint8_t>(CommandType::DEFEND): {
            const float defend_x = static_cast<float>(cmd.target_x) / command_position_scale_;
            const float defend_y = static_cast<float>(cmd.target_y) / command_position_scale_;
            defend_area(static_cast<EntityId>(cmd.entity_id), defend_x, defend_y);
            break;
        }
        case static_cast<uint8_t>(CommandType::PATROL): {
            const float patrol_x = static_cast<float>(cmd.target_x) / command_position_scale_;
            const float patrol_y = static_cast<float>(cmd.target_y) / command_position_scale_;
            patrol_unit(static_cast<EntityId>(cmd.entity_id), patrol_x, patrol_y);
            break;
        }
        default:
            break;
    }
}


} // namespace rts

using namespace rts;

extern "C" {
    // AI bindings share the same owner as fixed-tick simulation updates.
    void ai_init() { get_simulation()->ai_manager().reset(); }
    void ai_update(float delta_ms) { get_simulation()->ai_manager().update(delta_ms); }
    void ai_reset() { get_simulation()->ai_manager().reset(); }
    void ai_set_faction_id(int faction_id) {
        if (faction_id < 0 || faction_id > static_cast<int>(FactionId::INDUSTRIAL_EXPERIMENTAL)) return;
        get_simulation()->ai_manager().set_faction_id(static_cast<FactionId>(faction_id));
    }
    int ai_get_visible_unit_count() {
        return static_cast<int>(get_simulation()->ai_manager().get_visible_units().size());
    }
    int ai_get_enemy_unit_count() {
        return static_cast<int>(get_simulation()->ai_manager().get_enemy_units().size());
    }

    // Economy getters for GDExtension
    int economy_get_resource_node_count() {
        return static_cast<int>(get_simulation()->production_manager().resource_nodes().size());
    }
    
    bool economy_get_resource_node_info(int node_id, float* out_x, float* out_y, float* out_amount, int* out_type) {
        auto it = get_simulation()->production_manager().resource_nodes().find(static_cast<EntityId>(node_id));
        if (it == get_simulation()->production_manager().resource_nodes().end()) {
            return false;
        }
        *out_x = it->second.x;
        *out_y = it->second.y;
        *out_amount = it->second.amount;
        *out_type = static_cast<int>(it->second.type);
        return true;
    }
    
    bool economy_get_storage_info(int storage_id, float* out_metal_storage, float* out_energy_storage,
                                  float* out_metal_capacity, float* out_energy_capacity) {
        auto it = get_simulation()->production_manager().storages().find(static_cast<EntityId>(storage_id));
        if (it == get_simulation()->production_manager().storages().end()) {
            return false;
        }
        *out_metal_storage = it->second.metal_storage;
        *out_energy_storage = it->second.energy_storage;
        *out_metal_capacity = it->second.metal_capacity;
        *out_energy_capacity = it->second.energy_capacity;
        return true;
    }

    bool economy_get_tactical_resources(int storage_id, float* out_materials, float* out_materials_capacity,
                                        float* out_fuel, float* out_fuel_capacity,
                                        float* out_power_generation_mw, float* out_power_demand_mw,
                                        float* out_power_reserve_mw) {
        if (!out_materials || !out_materials_capacity || !out_fuel || !out_fuel_capacity ||
            !out_power_generation_mw || !out_power_demand_mw || !out_power_reserve_mw) return false;
        const auto* resources = get_simulation()->production_manager().tactical_resources(static_cast<EntityId>(storage_id));
        if (!resources) return false;
        *out_materials = resources->materials.current;
        *out_materials_capacity = resources->materials.max;
        *out_fuel = resources->fuel.current;
        *out_fuel_capacity = resources->fuel.capacity;
        *out_power_generation_mw = resources->power.generation_mw;
        *out_power_demand_mw = resources->power.demand_mw;
        *out_power_reserve_mw = resources->power.reserve_mw();
        return true;
    }
    
    int economy_get_queue_size(int line_id) {
        auto it = get_simulation()->production_manager().production_lines().find(static_cast<EntityId>(line_id));
        if (it == get_simulation()->production_manager().production_lines().end()) {
            return 0;
        }
        return static_cast<int>(it->second.queue.size());
    }
    
    int economy_get_completed_build_count() {
        return get_simulation()->production_manager().get_construction_count();
    }
}

extern "C" {
    // Combat getters for GDExtension
    bool combat_get_unit_health(int entity_id, float* out_current, float* out_max) {
        if (!out_current || !out_max) return false;
        float current, max;
        if (!::simulation_get_unit_health(entity_id, &current, &max)) {
            return false;
        }
        *out_current = current;
        *out_max = max;
        return true;
    }
    
    int combat_get_unit_is_dead(int entity_id) {
        return ::simulation_get_unit_is_dead(entity_id);
    }
    
    bool combat_apply_damage(int entity_id, float damage) {
        return get_simulation()->apply_damage(static_cast<EntityId>(entity_id), damage);
    }
    
    int combat_get_unit_faction_id(int entity_id) {
        FactionId faction_id;
        if (!get_simulation()->get_unit_faction_id(static_cast<EntityId>(entity_id), faction_id)) {
            return static_cast<int>(FactionId::ELITE_PRECISION);
        }
        return static_cast<int>(faction_id);
    }
}

extern "C" {
    // Logistics getters for GDExtension
    int logistics_carrier_deck_occupancy(int facility_id) {
        return static_cast<int>(get_simulation()->logistics_manager().carrier_deck_occupancy(static_cast<EntityId>(facility_id)));
    }
    
    int logistics_takeoff_queue_size(int facility_id) {
        return static_cast<int>(get_simulation()->logistics_manager().takeoff_queue_size(static_cast<EntityId>(facility_id)));
    }
    
    int logistics_landing_queue_size(int facility_id) {
        return static_cast<int>(get_simulation()->logistics_manager().landing_queue_size(static_cast<EntityId>(facility_id)));
    }
    
    int logistics_active_runway_operations(int facility_id) {
        return static_cast<int>(get_simulation()->logistics_manager().active_runway_operations(static_cast<EntityId>(facility_id)));
    }
    
    bool logistics_is_safe_return(int entity_id) {
        return get_simulation()->logistics_manager().is_safe_return(static_cast<EntityId>(entity_id), get_simulation()->pathfinding());
    }
    
    int logistics_get_intelligence_age(int entity_id) {
        Intelligence* intel = get_simulation()->logistics_manager().get_intelligence(static_cast<EntityId>(entity_id));
        if (!intel) return -1;
        return static_cast<int>(get_simulation()->simulation_tick() - intel->last_seen_tick);
    }
    
    bool logistics_is_intelligence_stale(int entity_id) {
        Intelligence* intel = get_simulation()->logistics_manager().get_intelligence(static_cast<EntityId>(entity_id));
        if (!intel) return false;
        return (get_simulation()->simulation_tick() - intel->last_seen_tick) > 100;
    }
}


extern "C" {
    int territory_get_zone_count() {
        return static_cast<int>(get_simulation()->territorial_control_manager().zone_count());
    }
    
    bool territory_get_zone_info(int zone_id, float* out_x, float* out_y, int* out_state, int* out_type, int* out_security) {
        if (zone_id < 0 || zone_id >= territory_get_zone_count()) return false;
        if (!out_x || !out_y || !out_state || !out_type || !out_security) return false;
        
        auto& manager = get_simulation()->territorial_control_manager();
        const auto& zones = manager.get_zones();
        if (zone_id >= static_cast<int>(zones.size())) return false;
        
        const auto& zone = zones[zone_id];
        *out_x = zone.center_x;
        *out_y = zone.center_y;
        *out_state = static_cast<int>(zone.state);
        *out_type = static_cast<int>(zone.type);
        *out_security = static_cast<int>(zone.security_score);
        return true;
    }

    bool territory_get_installation_info(float x, float y, int* out_type, int* out_faction,
                                         int* out_active, int* out_constructing,
                                         float* out_progress, float* out_cost) {
        if (!out_type || !out_faction || !out_active || !out_constructing || !out_progress || !out_cost) return false;
        const auto state = get_simulation()->territorial_control_manager().get_installation_at(x, y);
        if (!state.active && !state.constructing) return false;
        *out_type = static_cast<int>(state.type);
        *out_faction = static_cast<int>(state.faction);
        *out_active = state.active ? 1 : 0;
        *out_constructing = state.constructing ? 1 : 0;
        *out_progress = state.construction_progress;
        *out_cost = state.construction_cost;
        return true;
    }
}
