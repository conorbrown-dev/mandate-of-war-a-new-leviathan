#include "simulation/number_types.hpp"
#include "simulation/legacy_float.hpp"
#include "mow/sim/hash.hpp"
#include <set>
#include "combat/air_domain.hpp"
#include <algorithm>
#include <cstdarg>
#include <cstring>
#include "util/host_io.hpp"

#include "simulation/simulation.hpp"
#include "mow/sim/trig.hpp"
#include "combat/legacy_timing.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/movement_tuning.hpp"
#include "network/types.hpp"
#include "network/buffer.hpp"
#include "network/serializer.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/weapon.hpp"
#include "ecs/components/resources.hpp"

namespace rts {

namespace {

} // namespace

Simulation* runtime_simulation() {
    static Simulation sim;
    return &sim;
}

Simulation::Simulation() {
    combat_manager_.set_event_sink([this](CombatEventKind kind, EntityId entity, Fixed vx, Fixed vy) {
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

void Simulation::refresh_unit_counts() {
    roster_.counts.fill(0);
    for (const auto entity : component_manager_.entities_with<Faction, UnitData>(entity_manager_.get_entities())) {
        const auto index = static_cast<size_t>(component_manager_.get_component<Faction>(entity)->faction_id);
        const auto* health = component_manager_.get_component<Health>(entity);
        if (index < FACTION_COUNT && (!health || !health->is_dead)) ++roster_.counts[index];
    }
}

int Simulation::unit_count(FactionId faction_id) const {
    const auto index = static_cast<size_t>(faction_id);
    return index < FACTION_COUNT ? roster_.counts[index] : 0;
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
        case SystemId::FeedPlayback: feed_playback(); break;
        case SystemId::ProcessNetworkCommands: process_network_commands(); break;
        case SystemId::ProcessCommands: process_commands(); break;
        case SystemId::Prediction: prediction_phase(); break;
        case SystemId::EngineerBuilds: update_engineer_builds(); break;
        case SystemId::Combat: combat_phase(); break;
        case SystemId::Roads: update_roads(); break;
        case SystemId::Territory: territorial_control_.update(); break;
        case SystemId::ControlPoints: update_control_points(); break;
        case SystemId::Reinforcements: update_reinforcements(); break;
        case SystemId::FuelSupply: update_fuel_supply(); break;
        case SystemId::PowerGrid: update_power_grid(); break;
        case SystemId::Ports: update_ports(); break;
        case SystemId::ReconFlights: update_recon_flights(); break;
        case SystemId::FerryFlights: update_ferry_flights(); break;
        case SystemId::AirDiscipline: update_air_discipline(); break;
        case SystemId::MatchResult: update_match_result(); break;
        case SystemId::VisionRefresh: refresh_vision_when_due(); break;
        case SystemId::PlayerIntelligence: update_player_intelligence(); break;
        case SystemId::Logistics: logistics_phase(); break;
        case SystemId::Economy: economy_phase(); break;
        case SystemId::Ai: if (ai_enabled_) ai_manager_->update(); break;
        case SystemId::MatchRecord: record_match_tick(); break;
        case SystemId::NetworkUpdate: if (network_) network_->end_tick(); break;
    }
}

SimulationState Simulation::get_state() const {
    SimulationState state;
    state.tick_number = tick_;
    
    const auto& entities = entity_manager_.get_entities();
    
    std::vector<EntityId> temp_entities;
    std::vector<Fixed> temp_pos_x, temp_pos_y;
    std::vector<Fixed> temp_vel_x, temp_vel_y;
    std::vector<Amount> temp_health_curr, temp_health_max;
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
                temp_vel_x.push_back(Fixed::zero());
                temp_vel_y.push_back(Fixed::zero());
            }

            if (hp) {
                temp_health_curr.push_back(hp->current);
                temp_health_max.push_back(hp->max);
                temp_is_dead.push_back(hp->is_dead ? 1 : 0);
            } else {
                temp_health_curr.push_back(Amount::zero());
                temp_health_max.push_back(Amount::zero());
                temp_is_dead.push_back(0);
            }
        }
    }
    
    std::vector<size_t> indices(temp_entities.size());
    for (size_t i = 0; i < indices.size(); ++i) {
        indices[i] = i;
    }
    
    std::sort(indices.begin(), indices.end(),   // total-order: the entity ids sorted by are unique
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

Entity Simulation::create_unit(Fixed x, Fixed y) {
    if (theater_.water_rules && !is_land_position(x, y)) return Entity{};

    Entity entity = entity_manager_.create_entity();
    logistics_manager_.clear_intelligence_memory(entity.id);
    
    Position pos = {x, y, Fixed::zero()};
    Velocity vel{};
    Health hp = {Amount::from_int(100), Amount::from_int(100)};
    
    Material mat = {balance_rules().economy.unit_supply_start, balance_rules().economy.unit_supply_capacity, Amount::zero()};
    
    Faction faction = {FactionId::ELITE_PRECISION};
    
    Weapon wep = {Amount::from_int(10), Fixed::from_int(100), mow::sim::kTicksPerSecond, Fixed::from_int(200),
                  Fixed::from_ratio(1, 2), Fixed::zero(), 0};
    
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
    if (component_manager_.get_component<Aircraft>(entity)) return grids_.air;
    if (component_manager_.get_component<NavalVessel>(entity)) return grids_.naval;
    return grids_.ground;
}
Pathfinding& Simulation::navigation_for(EntityId entity) {
    return const_cast<Pathfinding&>(std::as_const(*this).navigation_for(entity));
}

void Simulation::move_unit(EntityId entity, Fixed x, Fixed y) {
    move_unit_with_route(entity, x, y, x, y);
}

void Simulation::move_unit_with_route(EntityId entity, Fixed x, Fixed y, Fixed route_x, Fixed route_y) {
    orders_.queued_moves.erase(entity);
    assign_move_target(entity, x, y, route_x, route_y);
}

bool Simulation::queue_unit_move_with_route(EntityId entity, Fixed x, Fixed y, Fixed route_x, Fixed route_y) {
    if (orders_.move_targets.find(entity) == orders_.move_targets.end()) {
        orders_.queued_moves.erase(entity);
        return assign_move_target(entity, x, y, route_x, route_y);
    }
    const auto& navigation = navigation_for(entity);
    const auto* position = component_manager_.get_component<Position>(entity);
    auto& queue = orders_.queued_moves[entity];
    if (!position ||
        queue.size() + 1 >= MAX_MOVE_WAYPOINTS ||
        !navigation.is_walkable(navigation.to_grid_x(x), navigation.to_grid_y(y)) ||
        !navigation.is_walkable(navigation.to_grid_x(route_x), navigation.to_grid_y(route_y))) {
        if (queue.empty()) orders_.queued_moves.erase(entity);
        return false;
    }
    queue.push_back({{x, y, position->z}, {route_x, route_y, position->z}});
    return true;
}

std::vector<std::pair<Fixed, Fixed>> Simulation::get_unit_waypoints(EntityId entity) const {
    std::vector<std::pair<Fixed, Fixed>> waypoints;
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

bool Simulation::assign_move_target(EntityId entity, Fixed x, Fixed y, Fixed route_x, Fixed route_y) {
    auto& navigation = navigation_for(entity);
    auto* position = component_manager_.get_component<Position>(entity);
    auto* velocity = component_manager_.get_component<Velocity>(entity);
    if (!position || !velocity ||
        !navigation.is_walkable(navigation.to_grid_x(x), navigation.to_grid_y(y)) ||
        !navigation.is_walkable(navigation.to_grid_x(route_x), navigation.to_grid_y(route_y))) {
        return false;
    }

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
        Fixed ax, ay;
        if (owner && nearest_friendly_airfield(owner->faction_id, position->x, position->y, ax, ay) &&
            motion::within(ax - position->x, ay - position->y, balance_rules().orders.takeoff_airfield_reach) &&
            aircraft->fuel > Amount::zero()) {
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
    Fixed center_x,
    Fixed center_y,
    Fixed spacing,
    bool queued) {
    if (entities.empty() || spacing < movement::tuning().minimum_formation_spacing) return;

    // The smallest square that holds everyone: the whole square root, rounded up.
    const int count = static_cast<int>(entities.size());
    int columns = static_cast<int>(mow::sim::isqrt_u64(static_cast<uint64_t>(count)));
    if (columns * columns < count) ++columns;
    const int rows = (count + columns - 1) / columns;
    Fixed effective_spacing = spacing;
    // Slots closer than a hull length would only be fought over by unit
    // separation, so ground formation slots leave a gap between hulls.
    if (entities.size() > 1) {
        for (const auto entity : entities) {
            if (const auto* steering = component_manager_.get_component<GroundSteering>(entity)) {
                effective_spacing = mow::sim::max(effective_spacing,
                    Fixed::from_int(2) * steering->footprint_radius * movement::tuning().formation_hull_spacing);
            }
        }
    }
    const Fixed min_x = grids_.ground.west_centre(), max_x = grids_.ground.east_centre();
    const Fixed min_y = grids_.ground.north_centre(), max_y = grids_.ground.south_centre();
    if (columns > 1) effective_spacing = mow::sim::min(effective_spacing, (max_x - min_x) / Fixed::from_int(columns - 1));
    if (rows > 1) effective_spacing = mow::sim::min(effective_spacing, (max_y - min_y) / Fixed::from_int(rows - 1));

    const Fixed half_width = Fixed::from_int(columns - 1) * effective_spacing / Fixed::from_int(2);
    const Fixed half_height = Fixed::from_int(rows - 1) * effective_spacing / Fixed::from_int(2);
    const Fixed route_x = mow::sim::clamp(center_x, min_x + half_width, max_x - half_width);
    const Fixed route_y = mow::sim::clamp(center_y, min_y + half_height, max_y - half_height);

    for (std::size_t index = 0; index < entities.size(); ++index) {
        const int row = static_cast<int>(index) / columns;
        const int column = static_cast<int>(index) % columns;
        const Fixed arrival_x = route_x + Fixed::from_int(column) * effective_spacing - half_width;
        const Fixed arrival_y = route_y + Fixed::from_int(row) * effective_spacing - half_height;
        if (queued) queue_unit_move_with_route(entities[index], arrival_x, arrival_y, route_x, route_y);
        else move_unit_with_route(entities[index], arrival_x, arrival_y, route_x, route_y);
    }
}

void Simulation::stop_unit(EntityId entity) {
    orders_.patrol_orders.erase(entity);
    orders_.queued_moves.erase(entity);
    combat_manager_.unregister_entity(entity);
    auto* vel = component_manager_.get_component<Velocity>(entity);
    if (vel) {
        *vel = Velocity{};
    }
    orders_.move_targets.erase(entity);
}

void Simulation::attack_unit(EntityId entity, EntityId target_id) {
    combat_manager_.start_attack(entity, target_id, component_manager_);
}

void Simulation::patrol_unit(EntityId entity, Fixed x, Fixed y) {
    auto* position = component_manager_.get_component<Position>(entity);
    if (!position) return;
    stop_unit(entity);
    orders_.patrol_orders[entity] = {*position, {x, y, position->z}, false};
    move_unit(entity, x, y);
}

void Simulation::return_unit(EntityId entity) {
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
        if (!motion::within(vessel->x - facility->x, vessel->y - facility->y,
                            facility->max_recovery_distance)) return;
        auto funds = production_manager_.storages().find(base);
        const Amount fuel_cost = mow::sim::max(Amount::zero(), vessel->max_fuel - vessel->fuel);
        const Amount material_cost = mow::sim::product(fuel_cost, balance_rules().economy.naval_resupply_material_per_fuel);
        if (funds != production_manager_.storages().end() && funds->second.energy_storage >= fuel_cost &&
            funds->second.metal_storage >= material_cost) {
            funds->second.energy_storage -= fuel_cost;
            funds->second.metal_storage -= material_cost;
            // TEMPORARY Phase-2 bridge: naval recovery still consumes its
            // legacy logistics budget, so preserve the canonical Materials
            // snapshot until the logistics fuel migration removes this path.
            funds->second.tactical.materials.current = funds->second.metal_storage;
            logistics_manager_.resupply_naval_vessel(entity, fuel_cost);
        }
        stop_unit(entity);
        return;
    }

    if (component_manager_.get_component<Aircraft>(entity)) {
        auto estimate = logistics_manager_.estimate_safe_return(entity, grids_.ground);
        if (estimate.facility_id != INVALID_ENTITY) {
            stop_unit(entity);
            logistics_manager_.order_aircraft_return(entity, estimate.facility_id);
        } else {
            begin_airfield_return(entity);
        }
        return;
    }
    
    const Fixed return_radius = balance_rules().orders.return_stop_radius;
    if (motion::within(get_unit_x(entity) - base_pos->x,
                       get_unit_y(entity) - base_pos->y, return_radius)) {
        stop_unit(entity);
    } else {
        move_unit(entity, base_pos->x, base_pos->y);
    }
}

void Simulation::build_structure(EntityId entity, Fixed x, Fixed y, UnitType unit_type) {
    auto* faction = component_manager_.get_component<Faction>(entity);
    if (faction) order_unit(faction->faction_id, unit_type, x, y);
}

bool Simulation::order_unit(FactionId faction, UnitType type, Fixed x, Fixed y) {
    if (needs_delivery(type)) return order_delivery(faction, type);
    const EntityId line = production_manager_.faction_line(faction);
    return line != INVALID_ENTITY && production_manager_.queue_unit(line, faction, type, x, y);
}

bool Simulation::needs_delivery(UnitType type) const {
    if (!transport_.by_transport) return false;
    const auto proto = get_unit_prototypes().find(type);
    return proto != get_unit_prototypes().end() && !proto->second.is_aircraft && !proto->second.is_naval;
}

int Simulation::inbound_count(FactionId faction) const {
    int count = 0;
    for (const auto& force : transport_.inbound) count += force.faction == faction ? 1 : 0;
    return count;
}

int Simulation::inbound_unit_count(FactionId faction) const {
    int count = 0;
    for (const auto& force : transport_.inbound) count += force.faction == faction ? force.count : 0;
    return count;
}

bool Simulation::set_landing_zone(FactionId faction, Fixed x, Fixed y) {
    const auto index = static_cast<size_t>(faction);
    if (index >= FACTION_COUNT ||
        !grids_.ground.is_walkable(grids_.ground.to_grid_x(x), grids_.ground.to_grid_y(y)) || !is_land_position(x, y)) {
        return false;
    }
    transport_.has_landing_zone[index] = true;
    transport_.landing_zones[index] = {x, y};
    return true;
}

bool Simulation::landing_site(FactionId faction, Fixed& x, Fixed& y) const {
    Fixed airfield_x, airfield_y;
    if (territorial_control_.get_active_installation_position(faction, InstallationType::AIRFIELD, airfield_x, airfield_y)) {
        // Land just clear of the airfield's runway: beyond either end of its
        // 750 m site first, then beside it, taking the nearest ground that a
        // unit can actually stand on.
        for (const int distance : {460, 520, 600, 700, 850, 1000}) {
            for (const int direction : {1, -1}) {
                const Fixed site_y = airfield_y + Fixed::from_int(direction * distance);
                if (grids_.ground.is_walkable(grids_.ground.to_grid_x(airfield_x), grids_.ground.to_grid_y(site_y)) &&
                    is_land_position(airfield_x, site_y)) {
                    x = airfield_x;
                    y = site_y;
                    return true;
                }
            }
        }
        for (const int distance : {210, 300, 420}) {
            for (const int direction : {1, -1}) {
                const Fixed site_x = airfield_x + Fixed::from_int(direction * distance);
                if (grids_.ground.is_walkable(grids_.ground.to_grid_x(site_x), grids_.ground.to_grid_y(airfield_y)) &&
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
    if (index < FACTION_COUNT && transport_.has_landing_zone[index]) {
        x = transport_.landing_zones[index][0];
        y = transport_.landing_zones[index][1];
        return true;
    }
    return false;
}

std::string Simulation::delivery_refusal(FactionId faction, UnitType type) const {
    const auto proto = get_unit_prototypes().find(type);
    if (proto == get_unit_prototypes().end() || proto->second.faction != faction) return "UNKNOWN UNIT";
    Fixed x, y;
    if (!landing_site(faction, x, y)) return "AIRFIELD REQUIRED FOR REINFORCEMENTS";
    if (inbound_count(faction) >= balance_rules().transport.max_inbound_forces) return "TRANSPORT QUEUE FULL";
    if (unit_count(faction) + inbound_unit_count(faction) >= unit_cap_per_player()) return "UNIT CAP REACHED";
    const EntityId line = production_manager_.faction_line(faction);
    const auto line_it = production_manager_.production_lines().find(line);
    if (line_it == production_manager_.production_lines().end()) return "NO PRODUCTION LINE";
    const auto storage = production_manager_.storages().find(line_it->second.storage_id);
    const Amount cost = production_manager_.get_unit_metal_cost(faction, type);
    if (storage == production_manager_.storages().end() || storage->second.tactical.materials.current < cost) {
        return "INSUFFICIENT MATERIALS";
    }
    return {};
}

bool Simulation::order_delivery(FactionId faction, UnitType type) {
    if (!delivery_refusal(faction, type).empty()) return false;
    const auto& proto = get_unit_prototypes().at(type);
    const Amount cost = production_manager_.get_unit_metal_cost(faction, type);
    if (!production_manager_.deduct_faction_resources(faction, cost, Amount::zero())) return false;
    transport_.inbound.push_back({faction, type, tick_ + transport::airlift_ticks(proto.build_time_seconds)});
    return true;
}

bool Simulation::configure_transport_route(FactionId faction, GroundTransport mode,
                                            Fixed entry_x, Fixed entry_y, Fixed terminal_x, Fixed terminal_y) {
    const size_t side = static_cast<size_t>(faction);
    const int route = static_cast<int>(mode) - 1;
    if (side >= FACTION_COUNT || route < 0 || route >= 2) return false;
    const Fixed run_x = terminal_x - entry_x, run_y = terminal_y - entry_y;
    // 100 m to 20 km, measured as single precision measured it, and checked every 100 m or less.
    const auto length = legacy::Single::from_fixed(motion::length(run_x, run_y));
    if (length < transport::single_whole(100) || length > transport::single_whole(20000)) return false;
    const std::int64_t count = std::max<std::int64_t>(1, (length / transport::single_whole(100)).ceil_int());
    for (std::int64_t sample = 0; sample <= count; ++sample) {
        if (!is_land_position(entry_x + mow::sim::mul_div(run_x, sample, count),
                              entry_y + mow::sim::mul_div(run_y, sample, count))) return false;
    }
    transport_.routes[side][static_cast<size_t>(route)] = {true, entry_x, entry_y, terminal_x, terminal_y};
    if (mode == GroundTransport::ROAD) {
        RoadSegment paved;
        paved.owner = faction;
        paved.start_x = entry_x;
        paved.start_y = entry_y;
        paved.end_x = terminal_x;
        paved.end_y = terminal_y;
        paved.width = balance_rules().transport.route_road_width;
        paved.completed = true;
        apply_completed_road(paved);
    }
    return true;
}

Simulation::TransportRoute Simulation::transport_route(FactionId faction, GroundTransport mode) const {
    const size_t side = static_cast<size_t>(faction);
    const int route = static_cast<int>(mode) - 1;
    if (side >= FACTION_COUNT || route < 0 || route >= 2) return {};
    return transport_.routes[side][static_cast<size_t>(route)];
}

std::string Simulation::delivery_refusal_via(FactionId faction, UnitType type, GroundTransport mode) const {
    if (mode == GroundTransport::AIR) return delivery_refusal(faction, type);
    if (mode == GroundTransport::SEA) return sea_delivery_refusal(faction, type, 0);
    const auto proto = get_unit_prototypes().find(type);
    if (!transport_.by_transport || proto == get_unit_prototypes().end() || proto->second.faction != faction ||
        !needs_delivery(type)) return "UNKNOWN GROUND FORCE";
    if (!transport_route(faction, mode).enabled) return mode == GroundTransport::RAIL ? "RAIL ROUTE UNAVAILABLE" : "ROAD ROUTE UNAVAILABLE";
    if (inbound_count(faction) >= balance_rules().transport.max_inbound_forces) return "TRANSPORT QUEUE FULL";
    if (unit_count(faction) + inbound_unit_count(faction) >= unit_cap_per_player()) return "UNIT CAP REACHED";
    const EntityId line = production_manager_.faction_line(faction);
    const auto line_it = production_manager_.production_lines().find(line);
    if (line_it == production_manager_.production_lines().end()) return "NO PRODUCTION LINE";
    const auto storage = production_manager_.storages().find(line_it->second.storage_id);
    const Amount cost = production_manager_.get_unit_metal_cost(faction, type);
    if (storage == production_manager_.storages().end() || storage->second.tactical.materials.current < cost)
        return "INSUFFICIENT MATERIALS";
    return {};
}

bool Simulation::order_delivery_via(FactionId faction, UnitType type, GroundTransport mode) {
    if (mode == GroundTransport::AIR) return order_delivery(faction, type);
    if (mode == GroundTransport::SEA) return order_sea_delivery(faction, type, 0);
    if (!delivery_refusal_via(faction, type, mode).empty()) return false;
    const Amount cost = production_manager_.get_unit_metal_cost(faction, type);
    if (!production_manager_.deduct_faction_resources(faction, cost, Amount::zero())) return false;
    const auto route = transport_route(faction, mode);
    const Fixed length = motion::length(route.terminal_x - route.entry_x, route.terminal_y - route.entry_y);
    const TransportRules& rules = balance_rules().transport;
    const std::int64_t speed = mode == GroundTransport::RAIL ? rules.rail_speed : rules.road_speed;   // metres a second
    int queued_on_route = 0;
    for (const auto& inbound : transport_.inbound)
        if (inbound.faction == faction && inbound.route_mode == static_cast<uint8_t>(mode)) ++queued_on_route;
    const transport::Schedule schedule = transport::overland(
        get_unit_prototypes().at(type).build_time_seconds, queued_on_route, length, speed);
    InboundForce force{faction, type, tick_ + schedule.arrive};
    force.route_mode = static_cast<uint8_t>(mode);
    force.order_id = transport_.next_order_id++;
    force.launch_tick = tick_ + schedule.launch;
    transport_.inbound.push_back(force);
    return true;
}

size_t Simulation::issue_ground_transport_command(FactionId faction, UnitType type, GroundTransport mode) {
    if (mode != GroundTransport::ROAD && mode != GroundTransport::RAIL) return 0;
    if (!delivery_refusal_via(faction, type, mode).empty()) return 0;
    const EntityId post = production_manager_.faction_line(faction);
    if (post == INVALID_ENTITY) return 0;
    const uint32_t flag = mode == GroundTransport::ROAD ? ROAD_DELIVERY_ORDER_FLAG : RAIL_DELIVERY_ORDER_FLAG;
    return issue_commands({post}, faction, CommandType::BUILD, Fixed::zero(), Fixed::zero(), flag | static_cast<uint32_t>(type));
}

bool Simulation::add_port(uint32_t id, Fixed x, Fixed y, Fixed berth_x, Fixed berth_y, Fixed entry_x, Fixed entry_y, int owner) {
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
    const Fixed lane_x = port->berth_x - port->entry_x;
    const Fixed lane_y = port->berth_y - port->entry_y;
    // The lane's squared length counts as at least a square metre, so on a lane shorter than a
    // metre the point measured to stops short of the nearest. No shipped lane is that short.
    const bool stub = motion::closer_than(lane_x, lane_y, Fixed::one());
    // Only what the side can see blocks it, so a lane never gives away a hidden ship.
    for (const EntityId enemy : seen_enemies(faction)) {
        const auto* position = component_manager_.get_component<Position>(enemy);
        const auto* data = component_manager_.get_component<UnitData>(enemy);
        const auto* weapon = component_manager_.get_component<Weapon>(enemy);
        if (!position || !data || !weapon || weapon->damage <= Amount::zero()) continue;
        const auto prototype = get_unit_prototypes().find(static_cast<UnitType>(data->unit_type));
        if (prototype == get_unit_prototypes().end() || !prototype->second.is_naval) continue;
        const Fixed ship_x = position->x, ship_y = position->y;
        motion::PlanarPoint nearest = motion::nearest_on_segment(ship_x, ship_y, port->entry_x, port->entry_y,
                                                                 port->berth_x, port->berth_y);
        if (stub) {
            const Fixed along = mow::sim::clamp((ship_x - port->entry_x) * lane_x + (ship_y - port->entry_y) * lane_y,
                                                Fixed::zero(), Fixed::one());
            nearest = {port->entry_x + lane_x * along, port->entry_y + lane_y * along};
        }
        if (motion::within(ship_x - nearest.x, ship_y - nearest.y, balance_rules().transport.sea_lane_clearance)) return true;
    }
    return false;
}

EntityId Simulation::port_attack_target(FactionId faction, Fixed x, Fixed y, Fixed radius) const {
    EntityId best = INVALID_ENTITY;
    Fixed best_dx, best_dy;
    for (const auto& [id, port] : port_network_.ports()) {
        if (port.owner < 0 || port.owner == static_cast<int>(faction) || port.destroyed || port.entity == INVALID_ENTITY) continue;
        if (!is_visible_to(faction, port.entity)) continue;
        const Fixed dx = port.x - x, dy = port.y - y;
        if (!motion::within(dx, dy, radius)) continue;
        if (best != INVALID_ENTITY && motion::squared_less(best_dx, best_dy, dx, dy)) continue;   // further than the best
        best_dx = dx;
        best_dy = dy;
        best = port.entity;
    }
    return best;
}

uint32_t Simulation::nearest_port_to_post(FactionId faction, const std::vector<uint32_t>& ids) const {
    const auto storage = production_manager_.storages().find(production_manager_.faction_line(faction));
    uint32_t best = 0;
    Fixed best_dx, best_dy;
    for (const uint32_t id : ids) {
        const Port& port = *port_network_.port(id);
        Fixed dx, dy;
        if (storage != production_manager_.storages().end()) {
            dx = port.x - storage->second.x;
            dy = port.y - storage->second.y;
        }
        if (best != 0 && !motion::squared_less(dx, dy, best_dx, best_dy)) continue;
        best_dx = dx;
        best_dy = dy;
        best = id;
    }
    return best;
}

uint32_t Simulation::choose_port(FactionId faction) const {
    std::vector<uint32_t> open = port_network_.usable_by(static_cast<int>(faction));
    std::erase_if(open, [this, faction](uint32_t id) { return sea_lane_contested(faction, id); });
    return nearest_port_to_post(faction, open);
}

std::string Simulation::sea_delivery_refusal(FactionId faction, UnitType type, uint32_t port_id) const {
    const auto proto = get_unit_prototypes().find(type);
    if (!transport_.by_transport || proto == get_unit_prototypes().end() || proto->second.faction != faction ||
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
    if (inbound_count(faction) >= balance_rules().transport.max_inbound_forces) return "TRANSPORT QUEUE FULL";
    if (unit_count(faction) + inbound_unit_count(faction) >= unit_cap_per_player()) return "UNIT CAP REACHED";
    const EntityId line = production_manager_.faction_line(faction);
    const auto line_it = production_manager_.production_lines().find(line);
    if (line_it == production_manager_.production_lines().end()) return "NO PRODUCTION LINE";
    const auto storage = production_manager_.storages().find(line_it->second.storage_id);
    const Amount cost = production_manager_.get_unit_metal_cost(faction, type);
    if (storage == production_manager_.storages().end() || storage->second.tactical.materials.current < cost)
        return "INSUFFICIENT MATERIALS";
    return {};
}

bool Simulation::order_sea_delivery(FactionId faction, UnitType type, uint32_t port_id) {
    if (!sea_delivery_refusal(faction, type, port_id).empty()) return false;
    if (port_id == 0) port_id = choose_port(faction);
    const Port* port = port_network_.port(port_id);
    if (!port) return false;
    const Amount cost = production_manager_.get_unit_metal_cost(faction, type);
    if (!production_manager_.deduct_faction_resources(faction, cost, Amount::zero())) return false;
    const auto ship = cargo_ship_type(faction);
    const legacy::Single speed = ship
        ? transport::speed_at_least_one(legacy::Single::from_fixed(get_unit_prototypes().at(*ship).speed))
        : transport::single_whole(7);
    // The lane is measured between its ends as single precision holds them.
    const Fixed lane = motion::length(
        transport::single_rounded(port->berth_x) - transport::single_rounded(port->entry_x),
        transport::single_rounded(port->berth_y) - transport::single_rounded(port->entry_y));
    int queued_by_sea = 0;
    for (const auto& inbound : transport_.inbound)
        if (inbound.faction == faction && inbound.route_mode == static_cast<uint8_t>(GroundTransport::SEA)) ++queued_by_sea;
    // Orders fill a ship at a time; each further ship leaves a little later.
    const transport::Schedule schedule = transport::by_sea(
        get_unit_prototypes().at(type).build_time_seconds, queued_by_sea / balance_rules().transport.ship_capacity, lane, speed);
    InboundForce force{faction, type, tick_ + schedule.arrive};
    force.route_mode = static_cast<uint8_t>(GroundTransport::SEA);
    force.port_id = port_id;
    force.order_id = transport_.next_order_id++;
    force.launch_tick = tick_ + schedule.launch;
    transport_.inbound.push_back(force);
    return true;
}

bool Simulation::is_warship(UnitType type) const {
    const auto proto = get_unit_prototypes().find(type);
    return proto != get_unit_prototypes().end() && proto->second.is_naval && !proto->second.cargo_transport;
}

std::string Simulation::naval_order_refusal(FactionId faction, UnitType type) const {
    const auto proto = get_unit_prototypes().find(type);
    if (!transport_.by_transport || proto == get_unit_prototypes().end() || proto->second.faction != faction || !is_warship(type))
        return "UNKNOWN WARSHIP";
    if (port_network_.owned_by(static_cast<int>(faction)).empty()) return "NO PORT HELD";
    if (port_network_.usable_by(static_cast<int>(faction)).empty()) return "PORT DESTROYED";
    if (inbound_count(faction) >= balance_rules().transport.max_inbound_forces) return "TRANSPORT QUEUE FULL";
    if (unit_count(faction) + inbound_unit_count(faction) >= unit_cap_per_player()) return "UNIT CAP REACHED";
    const EntityId line = production_manager_.faction_line(faction);
    const auto line_it = production_manager_.production_lines().find(line);
    if (line_it == production_manager_.production_lines().end()) return "NO PRODUCTION LINE";
    const auto storage = production_manager_.storages().find(line_it->second.storage_id);
    const Amount cost = production_manager_.get_unit_metal_cost(faction, type);
    if (storage == production_manager_.storages().end() || storage->second.tactical.materials.current < cost)
        return "INSUFFICIENT MATERIALS";
    return {};
}

bool Simulation::order_naval_unit(FactionId faction, UnitType type) {
    if (!naval_order_refusal(faction, type).empty()) return false;
    // Built at the held port nearest the command post, contested or not.
    const uint32_t port_id = nearest_port_to_post(faction, port_network_.usable_by(static_cast<int>(faction)));
    if (port_id == 0) return false;
    const Amount cost = production_manager_.get_unit_metal_cost(faction, type);
    if (!production_manager_.deduct_faction_resources(faction, cost, Amount::zero())) return false;
    InboundForce force{faction, type,
        tick_ + transport::ticks_for(get_unit_prototypes().at(type).build_time_seconds)};
    force.route_mode = static_cast<uint8_t>(GroundTransport::SEA);
    force.port_id = port_id;
    force.naval_build = true;
    force.order_id = transport_.next_order_id++;
    force.launch_tick = force.arrive_tick;
    transport_.inbound.push_back(force);
    return true;
}

size_t Simulation::issue_naval_command(FactionId faction, UnitType type) {
    if (!naval_order_refusal(faction, type).empty()) return 0;
    const EntityId post = production_manager_.faction_line(faction);
    if (post == INVALID_ENTITY) return 0;
    return issue_commands({post}, faction, CommandType::BUILD, Fixed::zero(), Fixed::zero(), NAVAL_ORDER_FLAG | static_cast<uint32_t>(type));
}

size_t Simulation::issue_sea_delivery_command(FactionId faction, UnitType type, uint32_t port_id) {
    if (port_id > 255 || !sea_delivery_refusal(faction, type, port_id).empty()) return 0;
    const EntityId post = production_manager_.faction_line(faction);
    if (post == INVALID_ENTITY) return 0;
    return issue_commands({post}, faction, CommandType::BUILD, Fixed::zero(), Fixed::zero(),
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
    for (int attempt = 0; attempt < 24; ++attempt) {
        const motion::Angle bearing = motion::golden_spiral(force.order_id + static_cast<uint32_t>(attempt) * 5u);
        const Fixed reach = Fixed::from_int(25 + 8 * attempt);
        const Fixed x = port.x + mow::sim::cos(bearing) * reach;
        const Fixed y = port.y + mow::sim::sin(bearing) * reach;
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

void Simulation::update_ports() {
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
    port_network_.update(presence);
    repair_ports();
    sync_port_facilities();
}

// Engineers of the side that holds a port rebuild it, at a price in Materials.
// Rubble comes back into service once repair brings it back to the service health.
void Simulation::repair_ports() {
    for (const auto& [id, held] : port_network_.ports()) {
        if (held.owner < 0 || held.hp >= balance_rules().ports.max_health) continue;
        int engineers = 0;
        for (const auto unit : component_manager_.entities_with<Position, Faction, GroundSteering>(entity_manager_.get_entities())) {
            const auto* position = component_manager_.get_component<Position>(unit);
            const auto* faction = component_manager_.get_component<Faction>(unit);
            const auto* health = component_manager_.get_component<Health>(unit);
            if (!position || !faction || static_cast<int>(faction->faction_id) != held.owner || (health && health->is_dead) ||
                !is_construction_unit(unit)) continue;
            if (motion::within(position->x - held.x, position->y - held.y, balance_rules().ports.capture_radius)) ++engineers;
        }
        if (engineers == 0) continue;
        Port* port = port_network_.mutable_port(id);
        const Amount repaired = mow::sim::min(balance_rules().ports.max_health - port->hp, mow::sim::per_tick(balance_rules().ports.repair_per_second) * engineers);
        if (repaired <= Amount::zero() || !production_manager_.deduct_faction_resources(static_cast<FactionId>(port->owner), mow::sim::product(repaired, balance_rules().ports.repair_material_per_health), Amount::zero())) continue;
        port->hp = mow::sim::min(balance_rules().ports.max_health, port->hp + repaired);
        // A standing port's hit points live on its facility; repair mends that.
        if (port->entity != INVALID_ENTITY) {
            if (auto* facility = component_manager_.get_component<Health>(port->entity))
                facility->current = mow::sim::min(balance_rules().ports.max_health, facility->current + repaired);
        }
        if (port->destroyed && port->hp >= balance_rules().ports.service_health) port->destroyed = false;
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
            if (health) port->hp = mow::sim::clamp(health->current, Amount::zero(), balance_rules().ports.max_health);
            if (!health || health->is_dead || health->current <= Amount::zero()) {
                port->hp = Amount::zero();
                port->destroyed = true;
                destroy_unit(port->entity);
                port->entity = INVALID_ENTITY;
                continue;
            }
        } else if (port->entity != INVALID_ENTITY) {
            // The facility was removed elsewhere: it was destroyed.
            port->hp = Amount::zero();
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
            const Fixed quay_x = port->x, quay_y = port->y;
            component_manager_.add_component(facility.id, Position{quay_x, quay_y,
                                                                    terrain_.height_at(quay_x, quay_y)});
            component_manager_.add_component(facility.id, Health{port->hp, balance_rules().ports.max_health});
            component_manager_.add_component(facility.id, Faction{static_cast<FactionId>(port->owner)});
            component_manager_.add_component(facility.id, PortFacility{id});
            spatial_grid_.insert(facility.id, quay_x, quay_y);
            port->entity = facility.id;
        } else {
            // Capture changes the faction the facility belongs to.
            if (auto* faction = component_manager_.get_component<Faction>(port->entity)) {
                faction->faction_id = static_cast<FactionId>(port->owner);
            }
            if (auto* health = component_manager_.get_component<Health>(port->entity)) health->max = balance_rules().ports.max_health;
        }
    }
}

std::string Simulation::paradrop_refusal(FactionId faction, UnitType type, Fixed x, Fixed y, int count) const {
    const auto proto = get_unit_prototypes().find(type);
    if (proto == get_unit_prototypes().end() || proto->second.faction != faction) return "UNKNOWN UNIT";
    if (!transport_.by_transport || !needs_delivery(type) || !proto->second.airdrop) return "CANNOT BE AIRDROPPED";
    if (count < 1 || count > balance_rules().transport.max_paradrop_stick) return "BAD STICK SIZE";
    if (!cargo_aircraft_type(faction)) return "NO CARGO AIRCRAFT";
    if (!is_land_position(x, y) ||
        !grids_.ground.is_walkable(grids_.ground.to_grid_x(x), grids_.ground.to_grid_y(y))) return "NO DROP ZONE THERE";
    // Nobody jumps blind: the drop zone must be watched when the drop is ordered.
    if (!can_see(faction, x, y)) return "DROP ZONE NOT SCOUTED";
    if (inbound_count(faction) >= balance_rules().transport.max_inbound_forces) return "TRANSPORT QUEUE FULL";
    if (unit_count(faction) + inbound_unit_count(faction) + count > unit_cap_per_player()) return "UNIT CAP REACHED";
    const EntityId line = production_manager_.faction_line(faction);
    const auto line_it = production_manager_.production_lines().find(line);
    if (line_it == production_manager_.production_lines().end()) return "NO PRODUCTION LINE";
    const auto storage = production_manager_.storages().find(line_it->second.storage_id);
    const Amount cost = production_manager_.get_unit_metal_cost(faction, type) * count;
    if (storage == production_manager_.storages().end() || storage->second.tactical.materials.current < cost) {
        return "INSUFFICIENT MATERIALS";
    }
    return {};
}

legacy::Single Simulation::transport_entry_x() const {
    return legacy::Single::from_fixed(grids_.ground.west_centre()) - legacy::Single::from_fixed(grids_.ground.cell_extent());
}

transport::Schedule Simulation::paradrop_schedule(const UnitPrototype& prototype, Fixed drop_x) const {
    const auto cargo = cargo_aircraft_type(prototype.faction);
    const legacy::Single speed = cargo ? legacy::Single::from_fixed(get_unit_prototypes().at(*cargo).speed)
                                       : transport::single_whole(90);
    return transport::paradrop(prototype.build_time_seconds, drop_x,
                               transport_entry_x(), balance_rules().transport.paradrop_release_radius, speed);
}

uint32_t Simulation::paradrop_ticks(UnitType type, Fixed x) const {
    const auto proto = get_unit_prototypes().find(type);
    if (proto == get_unit_prototypes().end()) return 0;
    return paradrop_schedule(proto->second, x).arrive;
}

std::optional<UnitType> Simulation::cargo_aircraft_type(FactionId faction) const {
    std::optional<UnitType> cargo;
    for (const auto& [type, prototype] : get_unit_prototypes()) {
        if (prototype.faction == faction && prototype.cargo_transport && prototype.is_aircraft && (!cargo || type < *cargo)) cargo = type;
    }
    return cargo;
}

EntityId Simulation::launch_cargo_aircraft(FactionId faction, Fixed x, Fixed y) {
    const auto cargo = cargo_aircraft_type(faction);
    if (!cargo) return INVALID_ENTITY;
    const int spawned = create_unit_with_type(grids_.ground.west_centre() - grids_.ground.cell_extent(), y, *cargo, faction);
    if (spawned < 0) return INVALID_ENTITY;
    const auto transport = static_cast<EntityId>(spawned);
    if (auto* aircraft = component_manager_.get_component<Aircraft>(transport)) {
        aircraft->status = Aircraft::Status::AIRBORNE;
        aircraft->mission = Aircraft::Mission::RECON;
        aircraft->max_airborne_ticks = 0;
        aircraft->fuel_consumption_rate = Amount::zero();
        aircraft->material_consumption_rate = Amount::zero();
    }
    move_unit(transport, x, y);
    return transport;
}

bool Simulation::order_paradrop(FactionId faction, UnitType type, Fixed drop_x, Fixed drop_y, int count) {
    if (!paradrop_refusal(faction, type, drop_x, drop_y, count).empty()) return false;
    const Amount cost = production_manager_.get_unit_metal_cost(faction, type) * count;
    if (!production_manager_.deduct_faction_resources(faction, cost, Amount::zero())) return false;
    const transport::Schedule schedule = paradrop_schedule(get_unit_prototypes().at(type), drop_x);
    InboundForce force{faction, type, tick_ + schedule.arrive};
    force.airdrop = true;
    force.count = count;
    force.launch_tick = tick_ + schedule.launch;
    force.drop_x = drop_x;
    force.drop_y = drop_y;
    force.drop_sequence = transport_.paradrop_sequence++;
    transport_.inbound.push_back(force);
    return true;
}

size_t Simulation::issue_fuel_shipment_command(FactionId faction, bool by_sea) {
    const EntityId post = production_manager_.faction_line(faction);
    if (post == INVALID_ENTITY) return 0;
    return issue_commands({post}, faction, CommandType::BUILD, Fixed::zero(), Fixed::zero(),
        FUEL_SHIPMENT_ORDER_FLAG | (by_sea ? SEA_DELIVERY_ORDER_FLAG : 0u));
}

size_t Simulation::issue_paradrop_command(FactionId faction, UnitType type, Fixed x, Fixed y, int count) {
    const EntityId post = production_manager_.faction_line(faction);
    if (post == INVALID_ENTITY || count < 1 || count > balance_rules().transport.max_paradrop_stick) return 0;
    return issue_commands({post}, faction, CommandType::BUILD, x, y,
        PARADROP_ORDER_FLAG | (static_cast<uint32_t>(count) << PARADROP_COUNT_SHIFT) | static_cast<uint32_t>(type));
}

void Simulation::deliver_inbound_forces() {
    if (transport_.inbound.empty()) return;
    std::array<int, FACTION_COUNT> landed{};
    for (size_t index = 0; index < transport_.inbound.size();) {
        const auto force = transport_.inbound[index];
        Fixed site_x, site_y;
        if (force.airdrop && !force.released) {
            auto& flight = transport_.inbound[index];
            if (flight.transport == INVALID_ENTITY) {
                // Ready: the aircraft takes off from beyond the west map edge.
                if (tick_ >= flight.launch_tick)
                    flight.transport = launch_cargo_aircraft(flight.faction, flight.drop_x, flight.drop_y);
                ++index;
                continue;
            }
            const auto* position = component_manager_.get_component<Position>(flight.transport);
            if (!position || get_unit_is_dead(flight.transport)) {
                ++transport_.paradrops_lost[static_cast<size_t>(flight.faction)];
                transport_.inbound.erase(transport_.inbound.begin() + static_cast<std::ptrdiff_t>(index));
                continue;
            }
            const auto distance = legacy::Single::from_fixed(motion::length(
                flight.drop_x - position->x, flight.drop_y - position->y));
            const auto* data = component_manager_.get_component<UnitData>(flight.transport);
            const legacy::Single speed = transport::speed_at_least_one(
                data ? legacy::Single::from_fixed(data->speed) : transport::single_whole(90));
            if (distance <= legacy::Single::from_fixed(balance_rules().transport.paradrop_release_radius)) {
                // Released over the zone: the unit comes down under canopy and
                // the aircraft, unloaded, leaves the theatre.
                flight.released = true;
                flight.arrive_tick = tick_ + transport::parachute_ticks();
                destroy_unit(flight.transport);
                flight.transport = INVALID_ENTITY;
            } else {
                flight.arrive_tick = tick_ + transport::drop_flight_ticks(distance, balance_rules().transport.paradrop_release_radius, speed);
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
            auto& drop = transport_.inbound[index];
            while (drop.count > 0 && unit_count(drop.faction) < unit_cap_per_player() && land_paradrop(drop)) {
                ++drop.dropped;
                --drop.count;
            }
            if (drop.count <= 0) {
                transport_.inbound.erase(transport_.inbound.begin() + static_cast<std::ptrdiff_t>(index));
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
                unit_count(force.faction) >= unit_cap_per_player()) {
                ++index;
                continue;
            }
            bool launched = false;
            for (int attempt = 0; attempt < 16 && !launched; ++attempt) {
                const motion::Angle bearing = motion::golden_spiral(force.order_id + static_cast<uint32_t>(attempt) * 3u);
                const Fixed reach = Fixed::from_int(attempt == 0 ? 0 : 30 + 12 * attempt);
                launched = create_unit_with_type(port->berth_x + mow::sim::cos(bearing) * reach,
                    port->berth_y + mow::sim::sin(bearing) * reach, force.type, force.faction) >= 0;
            }
            if (launched) transport_.inbound.erase(transport_.inbound.begin() + static_cast<std::ptrdiff_t>(index));
            else ++index;
            continue;
        }
        if (force.route_mode == static_cast<uint8_t>(GroundTransport::SEA)) {
            auto& voyage = transport_.inbound[index];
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
                        const uint32_t window = tick_ + balance_rules().transport.convoy_window_ticks;
                        for (size_t other = 0; other < transport_.inbound.size() && carried < balance_rules().transport.ship_capacity; ++other) {
                            auto& candidate = transport_.inbound[other];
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
                ++transport_.ships_lost[static_cast<size_t>(voyage.faction)];
                std::erase_if(transport_.inbound, [ship](const InboundForce& other) { return other.transport == ship; });
                index = 0;
                continue;
            }
            if (!port) {
                ++index;
                continue;
            }
            const auto distance = legacy::Single::from_fixed(motion::length(
                transport::single_rounded(port->berth_x) - position->x,
                transport::single_rounded(port->berth_y) - position->y));
            const auto* data = component_manager_.get_component<UnitData>(ship);
            const legacy::Single speed = transport::speed_at_least_one(
                data ? legacy::Single::from_fixed(data->speed) : transport::single_whole(7));
            const auto berth_reach = legacy::Single::from_fixed(balance_rules().ports.berth_radius);
            voyage.arrive_tick = tick_ + transport::sailing_ticks(distance, berth_reach, speed);
            // A ship waits at the berth until its side holds the port and there is room.
            if (distance <= berth_reach && port->owner == static_cast<int>(voyage.faction) && !port->destroyed) {
                bool all_ashore = true;
                const size_t aboard_before = transport_.inbound.size();
                for (size_t aboard = 0; aboard < transport_.inbound.size();) {
                    if (transport_.inbound[aboard].transport != ship) {
                        ++aboard;
                        continue;
                    }
                    const InboundForce cargo = transport_.inbound[aboard];
                    if (unit_count(cargo.faction) < unit_cap_per_player() && unload_at_port(cargo, *port)) {
                        transport_.inbound.erase(transport_.inbound.begin() + static_cast<std::ptrdiff_t>(aboard));
                    } else {
                        all_ashore = false;
                        ++aboard;
                    }
                }
                if (all_ashore) destroy_unit(ship);
                // The list changed if anything came ashore: start the pass again.
                // Otherwise the ship is waiting for room, and the pass moves on.
                if (transport_.inbound.size() != aboard_before) index = 0;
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
            unit_count(force.faction) >= unit_cap_per_player()) {
            ++index;
            continue;
        }
        const int slot = landed[static_cast<size_t>(force.faction)]++;
        // Land in a loose block, spread so arrivals on one tick do not overlap.
        const Fixed spread_x = Fixed::from_int((slot % 6) * 14 - 35);   // columns centred on the site
        const Fixed spread_y = Fixed::from_int((slot / 6) * 14);
        // A force is only taken off the list once it is on the ground: if its
        // spot is refused, it tries the site itself, then circles and retries.
        const Fixed attempts[][2] = {{spread_x, spread_y}, {Fixed::zero(), Fixed::zero()}, {spread_x, -spread_y},
                                     {Fixed::from_int(-30), Fixed::from_int(30)}};
        bool landed_ok = false;
        for (const auto& offset : attempts) {
            if (create_unit_with_type(site_x + offset[0], site_y + offset[1], force.type, force.faction) >= 0) {
                landed_ok = true;
                break;
            }
        }
        if (landed_ok) {
            transport_.inbound.erase(transport_.inbound.begin() + static_cast<std::ptrdiff_t>(index));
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
    // Each unit of a stick has its own place in the sequence; the first of a
    // drop keeps the drop's own number, so single drops land where they did.
    const uint32_t sequence = force.drop_sequence + static_cast<uint32_t>(force.dropped) * 5u;
    uint32_t hash = sequence * 2654435761u;
    hash ^= hash >> 15;
    for (int attempt = 0; attempt < 12; ++attempt) {
        const motion::Angle bearing = motion::golden_spiral(sequence + static_cast<uint32_t>(attempt) * 7u);
        // 0.35 to 1 of the scatter, in millionths by the hash; from 0.4 of that, a tenth more each
        // try, up to all of it.
        const std::int64_t spread = 350000 + 650 * std::int64_t{(hash >> 8) % 1000u};
        const std::int64_t tenths = std::min(10, 4 + attempt);
        const Fixed reach = mow::sim::mul_div(balance_rules().transport.paradrop_scatter, spread * tenths, 10000000);
        const Fixed x = force.drop_x + mow::sim::cos(bearing) * reach;
        const Fixed y = force.drop_y + mow::sim::sin(bearing) * reach;
        if (!is_land_position(x, y) ||
            !grids_.ground.is_walkable(grids_.ground.to_grid_x(x), grids_.ground.to_grid_y(y))) continue;
        if (create_unit_with_type(x, y, force.type, force.faction) >= 0) return true;
    }
    return create_unit_with_type(force.drop_x, force.drop_y, force.type, force.faction) >= 0;
}

void Simulation::install_fob(EntityId entity, Fixed x, Fixed y, InstallationType installation_type) {
    auto* faction = component_manager_.get_component<Faction>(entity);
    if (!faction) return;
    
    const ForwardBaseRules& forward_base = balance_rules().forward_base;
    
    // Deduct resources from faction's economy
    if (!production_manager_.deduct_faction_resources(faction->faction_id, forward_base.material_cost, forward_base.fuel_cost)) {
        return;
    }
    
    // Add installation with construction tracking
    territorial_control_.add_installation(x, y, installation_type, faction->faction_id);
}

void Simulation::requisition_unit(EntityId entity, Fixed x, Fixed y, UnitType unit_type) {
    auto* faction = component_manager_.get_component<Faction>(entity);
    if (!faction) return;
    
    auto line_id = production_manager_.faction_line(faction->faction_id);
    if (line_id == INVALID_ENTITY) return;
    
    production_manager_.queue_requisition(line_id, faction->faction_id, unit_type, x, y);
}

void Simulation::harvest_resource(EntityId entity, Fixed at_x, Fixed at_y) {
    if (const EntityId depot = production_manager_.fuel_depot_at(at_x, at_y); depot != INVALID_ENTITY) {
        // A depot changes hands when a unit reaches it, not when one is ordered to.
        std::erase_if(fuel_.captures, [entity](const FuelCapture& capture) { return capture.unit == entity; });
        std::erase_if(sites_.captures, [entity](const SiteCapture& capture) { return capture.unit == entity; });
        if (component_manager_.get_component<Faction>(entity)) {
            const auto& node = production_manager_.resource_nodes().at(depot);
            fuel_.captures.push_back({entity, depot});
            move_unit(entity, node.x, node.y);
        }
        return;
    }
    EntityId extractor_id, node_id;
    if (!production_manager_.find_or_create_extractor(at_x, at_y, extractor_id, node_id)) {
        return;
    }
    const auto* faction = component_manager_.get_component<Faction>(entity);
    if (!faction || production_manager_.faction_line(faction->faction_id) == INVALID_ENTITY) return;
    if (production_manager_.extractors().find(extractor_id) == production_manager_.extractors().end()) return;
    // A field facility is a territorial objective. It changes hands when the
    // unit reaches it (update_site_captures), and a redirected unit gives up.
    std::erase_if(fuel_.captures, [entity](const FuelCapture& capture) { return capture.unit == entity; });
    std::erase_if(sites_.captures, [entity](const SiteCapture& capture) { return capture.unit == entity; });
    sites_.captures.push_back({entity, node_id, extractor_id});
    move_unit(entity, at_x, at_y);
}

// Claiming a site reroutes its single shared Materials output to the
// claimant's command storage.
void Simulation::update_site_captures() {
    std::erase_if(sites_.captures, [this](const SiteCapture& capture) {
        const auto node = production_manager_.resource_nodes().find(capture.node);
        const auto extractor = production_manager_.extractors().find(capture.extractor);
        const auto* position = component_manager_.get_component<Position>(capture.unit);
        const auto* faction = component_manager_.get_component<Faction>(capture.unit);
        const auto* health = component_manager_.get_component<Health>(capture.unit);
        if (node == production_manager_.resource_nodes().end() || extractor == production_manager_.extractors().end() ||
            !position || !faction || (health && health->is_dead)) return true;
        if (motion::within(node->second.x - position->x, node->second.y - position->y, balance_rules().economy.site_capture_radius)) {
            extractor->second.storage_id = production_manager_.faction_line(faction->faction_id);
            component_manager_.add_component(capture.unit, Harvester{capture.node, 0u, Amount::zero()});
            return true;
        }
        const auto target = orders_.move_targets.find(capture.unit);
        return target == orders_.move_targets.end() ||
            !motion::within(node->second.x - target->second.arrival.x,
                            node->second.y - target->second.arrival.y, balance_rules().economy.site_capture_radius);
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
        for (const auto& capture : sites_.captures) {
            const auto* faction = component_manager_.get_component<Faction>(capture.unit);
            if (capture.node != id || !faction) continue;
            status.capturing = true;
            status.capturing_faction = static_cast<int>(faction->faction_id);
        }
        sites.push_back(status);
    }
    std::sort(sites.begin(), sites.end(), [](const auto& a, const auto& b) { return a.id < b.id; });   // total-order: one per node id
    return sites;
}

bool Simulation::destroy_resource_site(EntityId entity, Fixed at_x, Fixed at_y) {
    if (!component_manager_.get_component<Faction>(entity)) return false;
    if (const EntityId depot = production_manager_.fuel_depot_at(at_x, at_y); depot != INVALID_ENTITY) {
        const auto* position = component_manager_.get_component<Position>(entity);
        const auto& node = production_manager_.resource_nodes().at(depot);
        if (!position || !motion::within(node.x - position->x, node.y - position->y,
                                         balance_rules().fuel.depot_capture_radius)) {
            return false;
        }
    }
    return production_manager_.destroy_resource_site(at_x, at_y);
}

void Simulation::defend_area(EntityId entity, Fixed spot_x, Fixed spot_y) {
    stop_unit(entity);
    FactionId faction = FactionId::ELITE_PRECISION;
    auto* faction_comp = component_manager_.get_component<Faction>(entity);
    if (faction_comp) faction = faction_comp->faction_id;
    const EntityId nearest_enemy = find_nearest_visible_enemy(faction, spot_x, spot_y, balance_rules().orders.defend_search_radius);
    if (nearest_enemy == 0) {
        move_unit(entity, spot_x, spot_y);
    } else {
        const auto* enemy_pos = component_manager_.get_component<Position>(nearest_enemy);
        if (enemy_pos) {
            const Fixed dx = enemy_pos->x - spot_x, dy = enemy_pos->y - spot_y;
            const Fixed dist = motion::length(dx, dy);
            if (dist > Fixed::zero()) {
                // A little way from the spot, toward the enemy.
                const Fixed stand = balance_rules().orders.defend_stand_distance;
                move_unit(entity, spot_x + dx * stand / dist, spot_y + dy * stand / dist);
            }
        }
    }
}


bool Simulation::is_visible_to(FactionId faction, EntityId target) const {
    const auto* position = component_manager_.get_component<Position>(target);
    const auto* hp = component_manager_.get_component<Health>(target);
    if (!position || !hp || hp->is_dead || hp->current <= Amount::zero()) return false;
    if (sight_.active) return is_watched(faction, target, position->x, position->y);
    return is_position_visible_to(faction, position->x, position->y);
}

EntityId Simulation::find_nearest_visible_enemy(FactionId faction, Fixed from_x, Fixed from_y, Fixed max_range) const {
    EntityId nearest = 0;
    // The distance to beat: the range itself, then the nearest enemy found. Compared exactly.
    Fixed best_x = mow::sim::min(mow::sim::max(max_range, Fixed::zero()), Fixed::from_int(40000));
    Fixed best_y;
    
    for (auto enemy : spatial_grid().query_in_region(from_x, from_y, max_range)) {
        const auto* enemy_faction = component_manager_.get_component<Faction>(enemy);
        const auto* health = component_manager_.get_component<Health>(enemy);
        if (!enemy_faction || !health || health->is_dead || health->current <= Amount::zero()) continue;
        if (enemy_faction->faction_id == faction) continue;
        
        const auto* position = component_manager_.get_component<Position>(enemy);
        if (!position) continue;
        
        const Fixed dx = position->x - from_x, dy = position->y - from_y;
        if (motion::squared_less(dx, dy, best_x, best_y) &&
            (!sight_.active || is_watched(faction, enemy, position->x, position->y))) {
            best_x = dx;
            best_y = dy;
            nearest = enemy;
        }
    }
    return nearest;
}

bool Simulation::is_position_visible_to(FactionId faction, Fixed x, Fixed y) const {
    if (sight_.active) return can_see(faction, x, y);
    // Whether (x, y) lies within `reach` of a point.
    const auto reaches = [at_x = x, at_y = y](Fixed from_x, Fixed from_y, Fixed reach) {
        return motion::within(from_x - at_x, from_y - at_y, reach);
    };
    for (const auto& source : sight_.sources) {
        if (source.faction == faction && reaches(source.x, source.y, source.radius)) return true;
    }
    // Whether a unit that is alive looks far enough to see the spot. Legacy untyped benchmark
    // units have no sensor and look as far as their weapon reaches.
    const auto looks_this_far = [&](EntityId observer) {
        const auto* health = component_manager_.get_component<Health>(observer);
        const auto* sensor = component_manager_.get_component<UnitData>(observer);
        const auto* weapon = component_manager_.get_component<Weapon>(observer);
        const auto* origin = component_manager_.get_component<Position>(observer);
        if (!health || health->is_dead || health->current <= Amount::zero() || !origin) return false;
        const Fixed range = sensor ? sensor->view_range : (weapon ? weapon->range : Fixed::zero());
        return range > Fixed::zero() && reaches(origin->x, origin->y, range);
    };
    if (observers_.active) {
        const size_t index = static_cast<size_t>(faction);
        if (index >= observers_.by_side.size()) return false;
        for (const auto observer : observers_.by_side[index]) {
            if (looks_this_far(observer)) return true;
        }
        return false;
    }
    for (auto observer : entity_manager_.get_entities()) {
        const auto* owner = component_manager_.get_component<Faction>(observer);
        if (owner && owner->faction_id == faction && looks_this_far(observer)) return true;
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
    if (!health || health->is_dead || health->current <= Amount::zero()) {
        log_message("VALIDATE_FAIL: no Health or dead (entity=%u current_millionths=%lld is_dead=%d)\n", cmd.entity_id,
                    static_cast<long long>(health ? health->current.raw() : -1), health ? health->is_dead : -1);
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
        return target && hp && !hp->is_dead && hp->current > Amount::zero() && target->faction_id != owner->faction_id &&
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
            // The same reach test the order makes when it runs (return_unit).
            const Fixed dx=facility ? vessel->x-facility->x : Fixed::zero();
            const Fixed dy=facility ? vessel->y-facility->y : Fixed::zero();
            const Amount fuel_cost = mow::sim::max(Amount::zero(), vessel->max_fuel - vessel->fuel);
            const Amount material_cost = mow::sim::product(fuel_cost, balance_rules().economy.naval_resupply_material_per_fuel);
            bool ok = facility && motion::within(dx, dy, facility->max_recovery_distance) &&
                funds->second.energy_storage>=fuel_cost && funds->second.metal_storage>=material_cost;
            if (!ok) log_message("VALIDATE_FAIL: RETURN naval position/fuel check failed (entity=%u dist_m=%lld fuel_millionths=%lld)\n", cmd.entity_id,
                                 static_cast<long long>(facility ? motion::length(dx, dy).round_int() : -1),
                                 static_cast<long long>((funds->second.energy_storage - vessel->max_fuel + vessel->fuel).raw()));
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
                        stick <= static_cast<uint32_t>(balance_rules().transport.max_paradrop_stick) &&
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
            prototype->second.recon_loiter_ticks == 0)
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
        if (!is_land_position(command_metres(cmd.target_x), command_metres(cmd.target_y))) return false;
        return true;
    }
    if (unit && unit->speed <= Fixed::zero()) {
        log_message("VALIDATE_FAIL: unit speed <= 0 (entity=%u speed_raw=%lld)\n", cmd.entity_id,
                    static_cast<long long>(unit->speed.raw()));
        return false;
    }
    const auto& navigation = navigation_for(cmd.entity_id);
    const Fixed x = command_metres(cmd.target_x);
    const Fixed y = command_metres(cmd.target_y);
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
    std::sort(ids.begin(), ids.end());   // total-order: plain ids, equal ones cannot be told apart
    if (std::adjacent_find(ids.begin(), ids.end()) != ids.end()) return 0;
    bool success = command_manager_.inject_local_commands(commands);
    return success ? commands.size() : 0;
}

bool Simulation::encode_command_steps(Fixed metres, int16_t& steps) const {
    const std::int64_t scaled =
        (legacy::Single::from_fixed(metres) * legacy::Single::from_int(command_position_scale_)).round_int();
    if (scaled < std::numeric_limits<int16_t>::min() || scaled > std::numeric_limits<int16_t>::max()) return false;
    steps = static_cast<int16_t>(scaled);
    return true;
}

size_t Simulation::issue_commands(const std::vector<EntityId>& entities, FactionId player,
                                 CommandType type, Fixed x, Fixed y, uint32_t extra) {
    int16_t encoded_x, encoded_y;
    if (!encode_command_steps(x, encoded_x) || !encode_command_steps(y, encoded_y) || entities.size() > MAX_COMMANDS_PER_TICK) return 0;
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
                                      Fixed x, Fixed y, Fixed spacing, bool queued) {
    int16_t spacing_steps = 0;
    if (spacing < movement::tuning().minimum_formation_spacing ||
        spacing > movement::tuning().maximum_formation_spacing || !encode_command_steps(spacing, spacing_steps)) return 0;
    return issue_commands(ids, player, CommandType::MOVE, x, y,
                          static_cast<uint32_t>(spacing_steps) | (queued ? MOVE_QUEUE_FLAG : 0u));
}
size_t Simulation::issue_stop_commands(const std::vector<EntityId>& ids, FactionId player) {
    return issue_commands(ids, player, CommandType::STOP);
}
size_t Simulation::issue_attack_commands(const std::vector<EntityId>& ids, FactionId player, EntityId target) {
    return issue_commands(ids, player, CommandType::ATTACK, Fixed::zero(), Fixed::zero(), target);
}
size_t Simulation::issue_return_commands(const std::vector<EntityId>& ids, FactionId player) {
    return issue_commands(ids, player, CommandType::RETURN);
}
size_t Simulation::issue_build_commands(const std::vector<EntityId>& ids, FactionId player,
                                       Fixed x, Fixed y, int64_t unit_type) {
    if (unit_type < 0 || unit_type > 255) return 0;
    return issue_commands(ids, player, CommandType::BUILD, x, y, static_cast<uint32_t>(unit_type));
}
size_t Simulation::issue_structure_command(EntityId engineer, FactionId faction, uint8_t structure_type,
                                           Fixed x, Fixed y) {
    if (structure_type > 3) return 0;
    return issue_commands({engineer}, faction, CommandType::BUILD, x, y, STRUCTURE_ORDER_FLAG | structure_type);
}

std::string Simulation::structure_order_refusal(FactionId faction, uint8_t structure_type, Fixed x, Fixed y) const {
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

size_t Simulation::issue_faction_structure_command(FactionId faction, uint8_t structure_type, Fixed x, Fixed y) {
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

size_t Simulation::issue_queue_unit_command(FactionId faction, UnitType type, Fixed x, Fixed y) {
    if (!unit_order_refusal(faction, type).empty()) return 0;
    return issue_commands({production_manager_.faction_line(faction)}, faction, CommandType::QUEUE_UNIT, x, y,
                          static_cast<uint32_t>(type));
}

std::string Simulation::road_order_refusal(EntityId engineer, FactionId owner, Fixed start_x, Fixed start_y,
                                           Fixed end_x, Fixed end_y) const {
    if (!entity_manager_.is_alive(engineer) || component_manager_.get_component<GroundSteering>(engineer) == nullptr) {
        return "NO AVAILABLE ENGINEER";
    }
    const auto* faction = component_manager_.get_component<Faction>(engineer);
    if (!faction || faction->faction_id != owner) return "NOT THIS SIDE'S ENGINEER";
    if (!validate_road_placement(start_x, start_y, end_x, end_y)) return "ROAD CANNOT RUN THERE";
    const auto* funds = production_manager_.tactical_resources(production_manager_.faction_storage(owner));
    if (!funds || funds->materials.current < get_road_settings().material_cost) return "INSUFFICIENT MATERIALS";
    return {};
}

size_t Simulation::issue_queue_road_command(EntityId engineer, FactionId owner, Fixed start_x, Fixed start_y,
                                            Fixed end_x, Fixed end_y) {
    if (!road_order_refusal(engineer, owner, start_x, start_y, end_x, end_y).empty()) return 0;
    // The end point rides in `extra` as two int16 at the command scale.
    int16_t ex = 0, ey = 0;
    if (!encode_command_steps(end_x, ex) || !encode_command_steps(end_y, ey)) return 0;
    return issue_commands({engineer}, owner, CommandType::QUEUE_ROAD, start_x, start_y,
                          (static_cast<uint32_t>(static_cast<uint16_t>(ex)) << 16) | static_cast<uint32_t>(static_cast<uint16_t>(ey)));
}

std::string Simulation::destroy_site_refusal(EntityId entity, Fixed at_x, Fixed at_y) const {
    if (!component_manager_.get_component<Faction>(entity)) return "NO SUCH UNIT";
    if (const EntityId depot = production_manager_.fuel_depot_at(at_x, at_y); depot != INVALID_ENTITY) {
        const auto* position = component_manager_.get_component<Position>(entity);
        const auto& node = production_manager_.resource_nodes().at(depot);
        if (!position || !motion::within(node.x - position->x, node.y - position->y,
                                         balance_rules().fuel.depot_capture_radius)) return "TOO FAR FROM THE DEPOT";
    }
    if (production_manager_.resource_site_at(at_x, at_y) == INVALID_ENTITY) return "NO SITE THERE";
    return {};
}

size_t Simulation::issue_destroy_site_command(EntityId entity, FactionId faction, Fixed x, Fixed y) {
    if (!destroy_site_refusal(entity, x, y).empty()) return 0;
    return issue_commands({entity}, faction, CommandType::DESTROY_SITE, x, y);
}

std::string Simulation::reinforcement_zone_refusal(FactionId player, Fixed x, Fixed y) const {
    if (player != reinforcement_delivery_.owner()) return "NOT THIS SIDE'S DELIVERY";
    if (!reinforcement_delivery_.can_select_airfield()) return "NO DELIVERY TO SELECT FOR";
    Fixed airfield_x, airfield_y;
    if (!territorial_control_.get_active_installation_position_near(player, InstallationType::AIRFIELD, x, y,
                                                                    balance_rules().reinforcement.airfield_pick_reach, airfield_x, airfield_y)) {
        return "SELECT A FRIENDLY AIRFIELD";
    }
    return {};
}

size_t Simulation::issue_reinforcement_zone_command(FactionId player, Fixed x, Fixed y) {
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

std::string Simulation::engineer_build_refusal(EntityId engineer, FactionId faction, uint16_t build_type, Fixed x, Fixed y) const {
    if (!is_construction_unit(engineer)) return "NOT A CONSTRUCTION UNIT";
    const auto* owner = component_manager_.get_component<Faction>(engineer);
    if (!owner || owner->faction_id != faction) return "NOT THIS SIDE'S ENGINEER";
    if (build_type >= 100) {
        const std::string refusal = structure_order_refusal(faction, static_cast<uint8_t>(build_type - 100), x, y);
        if (!refusal.empty()) return refusal;
        if (overlaps_builds(waiting_builds(engineer), static_cast<uint8_t>(build_type - 100), x, y, command_metres(1))) {
            return "SITE TAKEN BY A WAITING BUILD";
        }
        return {};
    }
    if (build_type > 255) return "UNKNOWN BUILD";
    return unit_order_refusal(faction, static_cast<UnitType>(build_type));
}

size_t Simulation::issue_engineer_build_command(EntityId engineer, FactionId faction, uint16_t build_type, Fixed x, Fixed y, bool queued) {
    if (!engineer_build_refusal(engineer, faction, build_type, x, y).empty()) return 0;
    return issue_commands({engineer}, faction, CommandType::ENGINEER_BUILD, x, y,
                          static_cast<uint32_t>(build_type) | (queued ? ENGINEER_BUILD_QUEUE_FLAG : 0u));
}

namespace {
// Nearer the site than this (the root of 0.001 m), the engineer has no side it comes from.
constexpr Fixed kNoDirectionMeters = Fixed::from_raw(2072);
}  // namespace

bool Simulation::start_engineer_build(EntityId engineer, PendingBuild& build) {
    const auto* position = component_manager_.get_component<Position>(engineer);
    if (!position) return false;
    // The direction from the engineer to the site; due +x if it is standing on it.
    const Fixed target_x = build.target.x, target_y = build.target.y;
    Fixed toward_x = target_x - position->x;
    Fixed toward_y = target_y - position->y;
    Fixed length = motion::length(toward_x, toward_y);
    if (length < kNoDirectionMeters) { toward_x = Fixed::one(); toward_y = Fixed::zero(); length = Fixed::one(); }
    // From the centre of a unit's build site; a structure's is worked out below.
    Fixed standoff = balance_rules().orders.unit_build_standoff;
    if (build.build_type >= 100) {
        // Stand just past the structure's clearance, on the side the engineer comes from.
        const StructureSiteRules rules = structure_site_rules(static_cast<uint8_t>(build.build_type - 100));
        const Fixed cell = grids_.ground.cell_extent();
        const Fixed clearance = cell + cell / Fixed::from_int(2);
        const Fixed half_x = rules.footprint_x / Fixed::from_int(2) + clearance;
        const Fixed half_y = rules.footprint_y / Fixed::from_int(2) + clearance;
        if (half_x > Fixed::zero() && half_y > Fixed::zero()) {
            // How far along that direction the clearance box is left: by its nearer face.
            Fixed edge = Fixed::max();
            const auto leaves_at = [&](Fixed half, Fixed toward) {
                if (toward != Fixed::zero())
                    edge = mow::sim::min(edge, mow::sim::mul_div(half, length.raw(), mow::sim::abs(toward).raw()));
            };
            leaves_at(half_x, toward_x);
            leaves_at(half_y, toward_y);
            // Beyond the structure's clearance edge.
            standoff = edge + balance_rules().orders.structure_build_standoff_margin;
        }
    }
    // `standoff` back from the site along that direction, multiplied before it is divided.
    build.approach = Position{target_x - mow::sim::mul_div(toward_x, standoff.raw(), length.raw()),
                              target_y - mow::sim::mul_div(toward_y, standoff.raw(), length.raw()), Fixed::zero()};
    move_unit_with_route(engineer, build.approach.x, build.approach.y,
                         build.approach.x + movement::tuning().minimum_formation_spacing, build.approach.y + movement::tuning().minimum_formation_spacing);
    build.started = true;
    return true;
}

bool Simulation::overlaps_builds(const std::deque<PendingBuild>& waiting, uint8_t structure_type, Fixed x, Fixed y,
                                 Fixed slack) const {
    const Fixed two = Fixed::from_int(2);
    const StructureSiteRules rules = structure_site_rules(structure_type);
    // The same clearance a claimed site keeps (site_claimed).
    const Fixed margin = grids_.ground.cell_extent() - slack;
    for (const PendingBuild& build : waiting) {
        if (build.build_type < 100) continue;
        const StructureSiteRules other = structure_site_rules(static_cast<uint8_t>(build.build_type - 100));
        if (mow::sim::abs(x - build.target.x) < rules.footprint_x / two + other.footprint_x / two + margin &&
            mow::sim::abs(y - build.target.y) < rules.footprint_y / two + other.footprint_y / two + margin) {
            return true;
        }
    }
    return false;
}

std::deque<PendingBuild> Simulation::waiting_builds(EntityId engineer) const {
    std::deque<PendingBuild> waiting;
    const auto found = orders_.pending_builds.find(engineer);
    if (found != orders_.pending_builds.end()) waiting = found->second;
    for (const InputCommand& cmd : command_manager_.get_local_commands()) {
        if (static_cast<EntityId>(cmd.entity_id) != engineer ||
            cmd.cmd_type != static_cast<uint8_t>(CommandType::ENGINEER_BUILD)) continue;
        if ((cmd.extra & ENGINEER_BUILD_QUEUE_FLAG) == 0) waiting.clear();
        PendingBuild build;
        build.build_type = static_cast<uint16_t>(cmd.extra & 0xFFFFu);
        build.target = Position{command_metres(cmd.target_x), command_metres(cmd.target_y), Fixed::zero()};
        waiting.push_back(build);
    }
    return waiting;
}

bool Simulation::structure_site_occupied(EntityId engineer, uint8_t structure_type, Fixed x, Fixed y) const {
    return structure_site_claimed(structure_type, x, y) ||
           overlaps_builds(waiting_builds(engineer), structure_type, x, y, Fixed::zero());
}

namespace {
// The directions and rings a refused click is searched in (they were main.gd's).
constexpr uint32_t kSnapDirections = 16;
constexpr int kSnapRings = 4;
// Far beyond any theatre: nothing is searched there, and no sum below can overflow.
constexpr Fixed kFarthestSnapMeters = Fixed::from_raw(INT64_C(10000000) * Fixed::kOneRaw);
// To the nearest 1/256 m.
Fixed on_snap_step(Fixed value) { return Fixed::from_raw(((value.raw() + 128) >> 8) * 256); }
}  // namespace

std::optional<Simulation::SitePlace> Simulation::resolve_structure_site(EntityId engineer, uint8_t structure_type,
                                                                        Fixed x, Fixed y, Fixed tolerance) const {
    if (structure_site_rules(structure_type).footprint_x <= Fixed::zero()) return std::nullopt;
    const std::deque<PendingBuild> waiting = waiting_builds(engineer);
    const auto occupied = [&](Fixed at_x, Fixed at_y) {
        return structure_site_claimed(structure_type, at_x, at_y) ||
               overlaps_builds(waiting, structure_type, at_x, at_y, Fixed::zero());
    };
    // An occupied spot stays under the cursor: the player is pointing at a structure.
    if (occupied(x, y)) return std::nullopt;
    if (validate_structure_placement(structure_type, x, y)) return SitePlace{x, y, false};
    if (tolerance <= Fixed::zero() || tolerance > kFarthestSnapMeters || mow::sim::abs(x) > kFarthestSnapMeters ||
        mow::sim::abs(y) > kFarthestSnapMeters) return std::nullopt;
    for (int ring = 1; ring <= kSnapRings; ++ring) {
        const Fixed radius = mow::sim::mul_div(tolerance, ring, kSnapRings);
        for (uint32_t step = 0; step < kSnapDirections; ++step) {
            const auto angle = mow::sim::Angle::from_turn_fraction(step, kSnapDirections);
            const Fixed at_x = on_snap_step(x + radius * mow::sim::cos(angle));
            const Fixed at_y = on_snap_step(y + radius * mow::sim::sin(angle));
            if (!occupied(at_x, at_y) && validate_structure_placement(structure_type, at_x, at_y)) {
                return SitePlace{at_x, at_y, true};
            }
        }
    }
    return std::nullopt;
}

void Simulation::order_engineer_build(EntityId engineer, uint16_t build_type, Fixed x, Fixed y, bool queued) {
    // The order is judged again as it runs: a structure may not overlap one the engineer is
    // already waiting to build. The command carries the place rounded to its step, which may
    // bring a site that was accepted up to half a step closer, so a step is allowed for.
    if (build_type >= 100) {
        const auto waiting = orders_.pending_builds.find(engineer);
        if (waiting != orders_.pending_builds.end() &&
            overlaps_builds(waiting->second, static_cast<uint8_t>(build_type - 100), x, y, command_metres(1))) {
            log_message("VALIDATE_FAIL: build site overlaps a waiting build (entity=%u type=%u)\n", engineer, build_type);
            return;
        }
    }
    auto& builds = orders_.pending_builds[engineer];
    if (!queued) builds.clear();
    PendingBuild build;
    build.build_type = build_type;
    build.target = Position{x, y, Fixed::zero()};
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
            if (!motion::within(position->x - build.approach.x,
                                position->y - build.approach.y, balance_rules().orders.build_arrival_distance)) break;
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

size_t Simulation::issue_harvest_commands(const std::vector<EntityId>& ids, FactionId player, Fixed x, Fixed y) {
    return issue_commands(ids, player, CommandType::HARVEST, x, y);
}
size_t Simulation::issue_defend_commands(const std::vector<EntityId>& ids, FactionId player, Fixed x, Fixed y) {
    return issue_commands(ids, player, CommandType::DEFEND, x, y);
}
size_t Simulation::issue_install_commands(const std::vector<EntityId>& ids, FactionId player,
                                          Fixed x, Fixed y, InstallationType installation_type) {
    if (installation_type != InstallationType::FORWARD_OPERATING_BASE) return 0;
    return issue_commands(ids, player, CommandType::INSTALL, x, y,
                          static_cast<uint32_t>(installation_type));
}

void Simulation::refresh_contact_grid() {
    contacts_.cells.fill(0);
    for (const auto entity : component_manager_.entities_with<Position, Faction>(entity_manager_.get_entities())) {
        const auto* position = component_manager_.get_component<Position>(entity);
        const auto* faction = component_manager_.get_component<Faction>(entity);
        const auto* health = component_manager_.get_component<Health>(entity);
        if (health && health->is_dead) continue;
        const int cell_metres = movement::tuning().contact_cell_meters;
        const int cell_x = static_cast<int>(motion::grid_cell(position->x, cell_metres) &
                                            (movement::kContactGridCells - 1));
        const int cell_y = static_cast<int>(motion::grid_cell(position->y, cell_metres) &
                                            (movement::kContactGridCells - 1));
        contacts_.cells[static_cast<size_t>(cell_y * movement::kContactGridCells + cell_x)] |= static_cast<uint8_t>(1u << static_cast<int>(faction->faction_id));
    }
}

bool Simulation::near_enemy(Fixed x, Fixed y, FactionId faction) const {
    const int cell_metres = movement::tuning().contact_cell_meters;
    const int cell_x = static_cast<int>(motion::grid_cell(x, cell_metres));
    const int cell_y = static_cast<int>(motion::grid_cell(y, cell_metres));
    const uint8_t own = static_cast<uint8_t>(1u << static_cast<int>(faction));
    for (int row = cell_y - 2; row <= cell_y + 2; ++row) {
        for (int column = cell_x - 2; column <= cell_x + 2; ++column) {
            const int index = (row & (movement::kContactGridCells - 1)) * movement::kContactGridCells +
                (column & (movement::kContactGridCells - 1));
            if (contacts_.cells[static_cast<size_t>(index)] & ~own) return true;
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
    if (sight_.active && tick_ % balance_rules().sight.refresh_ticks == 0) refresh_vision();
}

void Simulation::prediction_phase() {
    if (tick_ % movement::tuning().contact_refresh_ticks == 1) refresh_contact_grid();
    const auto entities = component_manager_.entities_with<Position, Velocity>(entity_manager_.get_entities());
    // Each side's fuel store and each ground unit type's burn, looked up once a tick.
    std::array<Storage*, FACTION_COUNT> fuel_stores{};
    std::array<Amount, 256> burn_per_meter{};
    if (fuel_.ground_burn) {
        fuel_.starved.fill(0);
        for (size_t index = 0; index < FACTION_COUNT; ++index) {
            const auto store = production_manager_.storages().find(production_manager_.faction_storage(static_cast<FactionId>(index)));
            if (store != production_manager_.storages().end()) fuel_stores[index] = &store->second;
        }
        for (const auto& [type, prototype] : get_unit_prototypes()) {
            if (!prototype.is_aircraft && !prototype.is_naval)
                burn_per_meter[static_cast<uint8_t>(type)] = Amount::from_ratio(prototype.fuel_per_km.raw(), 1000 * Amount::kOneRaw);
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
        if ((aircraft && aircraft->status != Aircraft::Status::AIRBORNE) || (vessel && vessel->is_stranded)) {
            *vel = Velocity{};
            continue;
        }

        // Runway approaches own movement through rollout; generic point
        // steering must not move the plane a second time or stop it in mid-air.
        if (const auto ferry = orders_.ferry_flights.find(entity_id); ferry != orders_.ferry_flights.end() &&
            !ferry->second.leaving && !ferry->second.landed) continue;

        auto& navigation = navigation_for(entity_id);
        bool road_marching = false;
        const Fixed heading_x = vel->x;
        const Fixed heading_y = vel->y;
        auto target = orders_.move_targets.find(entity_id);
        if (target != orders_.move_targets.end()) {
            const Fixed dx = target->second.arrival.x - pos->x;
            const Fixed dy = target->second.arrival.y - pos->y;
            const Fixed distance = motion::length(dx, dy);
            const auto* data = component_manager_.get_component<UnitData>(entity_id);
            const Fixed base_move_speed = data ? data->speed : Fixed::from_int(12);
            const Fixed road_multiplier = vessel || aircraft
                ? Fixed::one() : navigation.movement_speed_multiplier(pos->x, pos->y);
            const auto* off_road = component_manager_.get_component<OffRoadWear>(entity_id);
            const Fixed wear_speed_penalty = off_road
                ? mow::sim::min(get_off_road_settings().maximum_speed_penalty,
                    mow::sim::fixed_of(off_road->accumulated) * get_off_road_settings().speed_penalty_per_wear)
                : Fixed::zero();
            const auto* unit_faction = component_manager_.get_component<Faction>(entity_id);
            road_marching = !vessel && !aircraft && unit_faction &&
                distance > movement::tuning().road_march_minimum_distance &&
                !near_enemy(pos->x, pos->y, unit_faction->faction_id);
            const Fixed move_speed = base_move_speed * road_multiplier * (Fixed::one() - wear_speed_penalty) *
                (road_marching ? movement::tuning().road_march_speed_multiplier : Fixed::one());
            const Fixed max_step = motion::per_tick(move_speed);

            const auto steer_toward = [&](Fixed desired_x, Fixed desired_y) {
                if (auto* steering = component_manager_.get_component<GroundSteering>(entity_id)) {
                    const auto zero = Fixed::zero();
                    const auto one = Fixed::one();
                    const Fixed sliver = Fixed::from_ratio(1, 1000);
                    const motion::Angle heading = steering->heading;
                    // Headings run from +y toward +x, so the angle of (x, y) is atan2(x, y).
                    const motion::Angle forward = mow::sim::atan2(desired_x, desired_y);
                    const Fixed forward_error = mow::sim::abs(motion::radians_of(forward - heading));
                    const Fixed max_reverse = steering->max_reverse_speed;
                    const bool reverse = !steering->can_pivot_turn && max_reverse > zero &&
                        forward_error >= steering->reverse_preference_threshold;
                    const motion::Angle desired = reverse ? forward + motion::Angle::half() : forward;
                    steering->desired_heading = desired;
                    const motion::Angle error = desired - heading;
                    const Fixed heading_error = motion::radians_of(error);
                    Fixed current_speed = steering->current_speed;
                    const Fixed speed_fraction = mow::sim::clamp(
                        mow::sim::abs(current_speed) / mow::sim::max(move_speed, sliver), zero, one);
                    const Fixed base_turn = steering->turn_rate;
                    const Fixed turn_rate = base_turn + (steering->turn_rate_at_speed - base_turn) * speed_fraction;
                    const Fixed alignment = mow::sim::max(zero, mow::sim::cos(error));
                    const Fixed direction = reverse ? -one : one;
                    const Fixed maximum_speed = reverse ? max_reverse : move_speed;
                    // Wheeled vehicles retain a crawl speed through a sharp turn,
                    // causing an arc rather than a stationary center-axis spin.
                    const Fixed maneuver_speed = steering->can_pivot_turn
                        ? zero : maximum_speed * movement::tuning().turn_crawl_speed_share;
                    // Begin braking before the arrival radius. This keeps the
                    // kinematic vehicle from teleporting onto its final slot.
                    const Fixed stopping_speed = mow::sim::sqrt(mow::sim::max(
                        zero,
                        Fixed::from_int(2) * steering->deceleration *
                            mow::sim::max(distance - movement::tuning().arrival_radius, zero)));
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
                    const Fixed minimum_radius = steering->minimum_turn_radius;
                    if (!steering->can_pivot_turn && bearing > Fixed::from_ratio(5, 100)) {
                        const Fixed fitting_radius = distance / (Fixed::from_int(2) * bearing);
                        Fixed fitting_speed;
                        if (fitting_radius >= minimum_radius) {
                            fitting_speed = steering->turn_rate_at_speed * fitting_radius;
                        } else {
                            // Tighter than the chassis radius: only low-speed
                            // maneuver authority, which fades with speed, can do it.
                            const Fixed authority = steering->maneuver_turn_rate * fitting_radius;
                            fitting_speed = authority / (one + authority / mow::sim::max(maximum_speed, sliver));
                        }
                        chosen_speed = mow::sim::min(chosen_speed,
                                                     mow::sim::max(fitting_speed, movement::tuning().minimum_turning_speed));
                    }
                    const Fixed desired_speed = direction * chosen_speed;
                    const Fixed rate = desired_speed > current_speed ? steering->acceleration : steering->deceleration;
                    const Fixed speed_change = motion::per_tick(rate * steering->steering_response);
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
                    const Fixed maneuver_rate = steering->maneuver_turn_rate * low_speed_fraction;
                    const Fixed permitted_turn_rate = steering->can_pivot_turn
                        ? turn_rate : mow::sim::min(turn_rate, mow::sim::max(radius_rate, maneuver_rate));
                    const Fixed turn_step = motion::per_tick(permitted_turn_rate);
                    // Within one step of the wanted heading the turn finishes exactly on it.
                    const motion::Angle turned = mow::sim::abs(heading_error) <= turn_step
                        ? desired
                        : heading + motion::angle_of(heading_error < zero ? -turn_step : turn_step);
                    steering->heading = turned;
                    steering->current_speed = current_speed;
                    vel->x = mow::sim::sin(turned) * current_speed;
                    vel->y = mow::sim::cos(turned) * current_speed;
                } else {
                    vel->x = desired_x * move_speed;
                    vel->y = desired_y * move_speed;
                }
            };

            // Aircraft cannot brake: count a pass within one step as arrival so
            // they never jitter around a point they overshoot each tick.
            const Fixed arrival_radius = aircraft
                ? mow::sim::max(movement::tuning().arrival_radius, max_step)
                : movement::tuning().arrival_radius;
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
                    const GridStep direction = navigation.flow_direction(
                        pos->x,
                        pos->y,
                        target->second.strategic_route.x,
                        target->second.strategic_route.y
                    );
                    if (direction.first == 0 && direction.second == 0) {
                        vel->x = vel->y = Fixed::zero();
                    } else {
                        steer_toward(Fixed::from_int(direction.first), Fixed::from_int(direction.second));
                    }
                }
            }
        }

        if (aircraft && orders_.move_targets.find(entity_id) == orders_.move_targets.end() && orbit_eligible(entity_id)) {
            const auto* data = component_manager_.get_component<UnitData>(entity_id);
            const Fixed speed = mow::sim::max(data ? data->speed : aircraft->cruise_speed, Fixed::one());
            auto orbit = orders_.air_orbits.find(entity_id);
            if (orbit == orders_.air_orbits.end()) {
                Fixed hx = heading_x, hy = heading_y;
                const Fixed pace = motion::length(hx, hy);
                if (pace < Fixed::from_ratio(1, 1000)) { hx = Fixed::one(); hy = Fixed::zero(); } else { hx /= pace; hy /= pace; }
                AirOrbit created;
                const AirRules& air = balance_rules().air;
                const Fixed radius = mow::sim::clamp(speed * Fixed::from_int(air.orbit_radius_seconds),
                                                     air.orbit_radius_min, air.orbit_radius_max);
                created.radius = radius;
                created.cx = pos->x - hy * radius;
                created.cy = pos->y + hx * radius;
                // The orbit's own angle is the mathematical one, from +x toward +y.
                created.angle = mow::sim::atan2(pos->y - created.cy, pos->x - created.cx);
                orbit = orders_.air_orbits.emplace(entity_id, created).first;
            }
            auto& circle = orbit->second;
            const Fixed radius = circle.radius;
            const motion::Angle angle = circle.angle + motion::orbit_step(speed, radius);
            circle.angle = angle;
            // The velocity that carries the plane to its next point on the circle in one tick.
            const Fixed per_second = Fixed::from_int(static_cast<int64_t>(mow::sim::kTicksPerSecond));
            vel->x = (circle.cx + mow::sim::cos(angle) * radius - pos->x) * per_second;
            vel->y = (circle.cy + mow::sim::sin(angle) * radius - pos->y) * per_second;
            vel->z = Fixed::zero();
        }

        const Fixed previous_x = pos->x;
        const Fixed previous_y = pos->y;
        // KEPT AT SINGLE PRECISION: where each tick's step ends is on the grid a float had (2 mm
        // at 28 km, 4 mm past 32 km; a parked unit is put back on it too). A slow ship far from
        // the middle therefore sails a little off its rated speed, about 0.1%, and without this
        // rounding sea deliveries and fuel by sea end on other ticks.
        pos->x = legacy::held(pos->x + motion::per_tick(vel->x));
        pos->y = legacy::held(pos->y + motion::per_tick(vel->y));
        if (fuel_.ground_burn && !aircraft && !vessel) {
            const Fixed driven = motion::length(pos->x - previous_x, pos->y - previous_y);
            const auto* data = component_manager_.get_component<UnitData>(entity_id);
            const auto* owner = component_manager_.get_component<Faction>(entity_id);
            const size_t side = owner ? static_cast<size_t>(owner->faction_id) : FACTION_COUNT;
            // Command posts and mod units have no unit type (-1) and burn nothing.
            const bool typed = data && data->unit_type >= 0 && static_cast<size_t>(data->unit_type) < burn_per_meter.size();
            const Amount need = typed ? mow::sim::times(burn_per_meter[static_cast<size_t>(data->unit_type)], driven) : Amount::zero();
            if (need > Amount::zero() && side < FACTION_COUNT && fuel_stores[side]) {
                auto& fuel = fuel_stores[side]->tactical.fuel;
                if (fuel.current >= need) {
                    fuel.current -= need;
                    fuel_stores[side]->energy_storage = fuel.current;
                } else {
                    // Out of fuel: the step is not taken.
                    pos->x = previous_x;
                    pos->y = previous_y;
                    vel->x = vel->y = Fixed::zero();
                    if (auto* steering = component_manager_.get_component<GroundSteering>(entity_id)) steering->current_speed = Fixed::zero();
                    ++fuel_.starved[side];
                }
            }
        }
        pos->z += motion::per_tick(vel->z);
        // Ground units follow the authoritative heightfield; aircraft and
        // vessels retain their own altitude/draft semantics.
        if (!aircraft && !vessel) {
            pos->z = terrain_.height_at(pos->x, pos->y);
        }
        if (auto* off_road = component_manager_.get_component<OffRoadWear>(entity_id)) {
            const Fixed driven = motion::length(pos->x - previous_x, pos->y - previous_y);
            if (driven > Fixed::zero()) {
                const bool on_road = navigation.traversal_cost(
                    navigation.to_grid_x(pos->x),
                    navigation.to_grid_y(pos->y)) < mow::sim::fixed_ratio(99, 100);
                const auto& settings = get_off_road_settings();
                const Fixed ground = on_road ? settings.road_wear_multiplier : Fixed::one();
                // A road march wears less by as much as it is faster.
                const Fixed march = road_marching ? movement::tuning().road_march_wear_share : Fixed::one();
                const Fixed unit_factor = off_road_unit_factor(off_road->unit_type);
                off_road->distance_traveled += driven;
                off_road->accumulated += off_road_cost(driven, settings.wear_per_meter, ground, march, unit_factor);
                if (auto* material = component_manager_.get_component<Material>(entity_id)) {
                    material->current = mow::sim::max(Amount::zero(), material->current -
                        off_road_cost(driven, settings.material_per_meter, ground, Fixed::one(), unit_factor));
                }
            }
        }
        if (auto* moved = component_manager_.get_component<Aircraft>(entity_id)) {
            moved->x = pos->x;
            moved->y = pos->y;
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
        vel->x = Fixed::zero();
        vel->y = Fixed::zero();
    }
    if (auto* steering = component_manager_.get_component<GroundSteering>(entity)) {
        steering->current_speed = Fixed::zero();
        if (steering->yielding) {
            // Stepping aside is not where the unit was sent: its settled goal,
            // which crowded arrival looks at, stays what it was.
            steering->yielding = false;
            steering->yield_ticks_left = 0;
            steering->yield_cooldown = static_cast<uint16_t>(movement::tuning().yield_cooldown_ticks);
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
        if (health && (health->is_dead || health->current <= Amount::zero())) continue;
        auto* pos = component_manager_.get_component<Position>(id);
        auto* steering = component_manager_.get_component<GroundSteering>(id);
        if (!pos || !steering) continue;
        const auto target = orders_.move_targets.find(id);
        // A yield ends when its move does: it arrived, was stopped, or timed out.
        if (steering->yield_cooldown > 0) --steering->yield_cooldown;
        if (steering->yield_retry > 0) --steering->yield_retry;
        if (steering->yielding) {
            if (target == orders_.move_targets.end()) {
                steering->yielding = false;
                steering->yield_ticks_left = 0;
                steering->yield_cooldown = static_cast<uint16_t>(movement::tuning().yield_cooldown_ticks);
            } else if (steering->yield_ticks_left == 0 || --steering->yield_ticks_left == 0) {
                complete_move(id);
                continue;
            }
        }
        bodies.push_back({id, pos, pos->x, pos->y, steering->footprint_radius,
                          target == orders_.move_targets.end() ? nullptr : &target->second, steering});
        max_radius = mow::sim::max(max_radius, bodies.back().radius);
    }
    if (bodies.size() < 2 || max_radius <= Fixed::zero()) return;

    const Fixed contact_slack = movement::tuning().separation_contact_slack;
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
            if (body.target) reserve(body.target->arrival.x, body.target->arrival.y, body.radius);
        }
    };
    const auto walkable = [this](Fixed fx, Fixed fy) {
        return grids_.ground.is_walkable(grids_.ground.to_grid_x(fx), grids_.ground.to_grid_y(fy)) && is_land_position(fx, fy);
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
                    if (++examined > static_cast<size_t>(movement::tuning().separation_max_neighbors)) return false;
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
        const Fixed hx = gs.yield_home_x, hy = gs.yield_home_y;
        if (motion::within(body.x - hx, body.y - hy, movement::tuning().yield_home_arrival)) {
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
            gs.yield_ticks_left = static_cast<uint16_t>(movement::tuning().yield_max_ticks);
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
        const Fixed tx = mover.target->arrival.x, ty = mover.target->arrival.y;
        // A unit sitting on the destination that is stopped, or is bound for
        // the same spot. A unit only driving through it does not count.
        const Fixed on_spot = contact * movement::tuning().separation_on_spot_fraction;
        if (motion::closer_than(other.x - tx, other.y - ty, on_spot) &&
            (!other.target ||
             motion::closer_than(other.target->arrival.x - tx, other.target->arrival.y - ty, on_spot))) return true;
        // A stopped unit that was sent to the same spot: the crowd around
        // that spot has reached it, so join the crowd's edge.
        if (other.target || !other.steering->has_settled_goal) return false;
        if (!motion::closer_than(other.steering->settled_goal_x - tx,
                                 other.steering->settled_goal_y - ty, on_spot)) return false;
        return motion::within(mover.x - tx, mover.y - ty, movement::tuning().crowded_arrival_distance);
    };
    const auto can_yield = [](const Body& body) {
        return !body.target && !body.steering->yielding && body.steering->yield_cooldown == 0 &&
               body.steering->yield_retry == 0;
    };
    const Fixed yield_overlap = movement::tuning().yield_overlap_fraction;
    const Fixed deep = movement::tuning().separation_deep_fraction;
    const Fixed mover_share = movement::tuning().separation_mover_share;
    const Fixed resolve = movement::tuning().separation_resolve_fraction;
    const Fixed half = Fixed::from_ratio(1, 2);
    for (uint32_t i = 0; i < bodies.size(); ++i) {
        const Body& a = bodies[i];
        const int32_t cx = cell_of(a.x), cy = cell_of(a.y);
        size_t examined = 0;
        for (int32_t ox = -1; ox <= 1 && examined < static_cast<size_t>(movement::tuning().separation_max_neighbors); ++ox) {
            for (int32_t oy = -1; oy <= 1 && examined < static_cast<size_t>(movement::tuning().separation_max_neighbors); ++oy) {
                const auto [begin, last] = bucket_of(key_of(cx + ox, cy + oy));
                // Bodies in a cell are in ascending order. Skip earlier pairs
                // without repeatedly scanning a crowded cell.
                const auto first = std::upper_bound(begin, last, Entry{key_of(cx + ox, cy + oy), i});
                for (auto entry = first; entry != last && examined < static_cast<size_t>(movement::tuning().separation_max_neighbors); ++entry) {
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
    // first, up to yield_max_per_tick of them a tick.
    if (!requested.empty()) {
        std::sort(requested.begin(), requested.end());   // total-order: one request per body
        size_t started = 0;
        for (const uint32_t yielder : requested) {
            if (started >= static_cast<size_t>(movement::tuning().yield_max_per_tick)) break;
            const YieldRequest& request = request_of[yielder];
            Body& mover = bodies[yielder];
            const Body& other = bodies[request.other];
            if (!can_yield(mover)) continue;
            const motion::Angle facing = mover.steering->heading;
            const Fixed forward_x = mow::sim::sin(facing), forward_y = mow::sim::cos(facing);
            const bool can_reverse = !mover.steering->can_pivot_turn && mover.steering->max_reverse_speed > Fixed::zero();
            const Fixed reverse_cosine = mow::sim::cos(mover.steering->reverse_preference_angle);
            bool found = false;
            Fixed best_cost = Fixed::max(), best_x, best_y;
            const Fixed touch = (mover.radius + other.radius) * contact_slack + movement::tuning().yield_margin;
            for (int ring = 0; ring < movement::tuning().yield_rings && !found; ++ring) {
                const Fixed reach = touch + Fixed::from_int(ring) * mover.radius;
                // The directions candidate spots are tried in, rotated from the way
                // the neighbour pushes the unit.
                for (int step = 0; step < movement::tuning().yield_directions; ++step) {
                    const motion::Angle turn = motion::Angle::from_turn_fraction(
                        static_cast<uint32_t>(step), static_cast<uint32_t>(movement::tuning().yield_directions));
                    const Fixed turn_cos = mow::sim::cos(turn), turn_sin = mow::sim::sin(turn);
                    const Fixed ux = request.away_x * turn_cos - request.away_y * turn_sin;
                    const Fixed uy = request.away_x * turn_sin + request.away_y * turn_cos;
                    const Fixed x = other.x + ux * reach;
                    const Fixed y = other.y + uy * reach;
                    const Fixed dx = x - mover.x, dy = y - mover.y;
                    const Fixed travel = motion::length(dx, dy);
                    if (travel < half) continue;
                    const Fixed aligned = (dx * forward_x + dy * forward_y) / travel; // 1 ahead, -1 behind
                    Fixed cost = travel + (Fixed::one() - aligned) * movement::tuning().yield_turn_penalty;
                    if (can_reverse && aligned <= reverse_cosine) cost += movement::tuning().yield_reverse_penalty;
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
                if (assign_move_target(mover.id, best_x, best_y, best_x, best_y)) {
                    GroundSteering& gs = *mover.steering;
                    // Home is the spot the unit was sent to when it is standing
                    // on it, so a unit shouldered aside several times does not
                    // drift by its stopping tolerance each time.
                    const bool on_goal = gs.has_settled_goal &&
                        motion::within(gs.settled_goal_x - mover.x, gs.settled_goal_y - mover.y,
                                       movement::tuning().yield_goal_snap);
                    const Fixed home_x = on_goal ? gs.settled_goal_x : mover.pos->x;
                    const Fixed home_y = on_goal ? gs.settled_goal_y : mover.pos->y;
                    gs.yielding = true;
                    gs.yield_ticks_left = static_cast<uint16_t>(movement::tuning().yield_max_ticks);
                    // Only worth returning to if what overlapped it was passing
                    // by: a unit that was stopped on top of another has no
                    // spot of its own to go back to.
                    if (!gs.yield_home_valid && request.other_moving) {
                        gs.yield_home_valid = true;
                        gs.yield_home_x = home_x;
                        gs.yield_home_y = home_y;
                        gs.yield_home_wait = static_cast<uint16_t>(movement::tuning().yield_return_wait_ticks);
                    }
                    mover.target = &orders_.move_targets.find(mover.id)->second;
                    reserve(best_x, best_y, mover.radius);
                    ++started;
                }
            } else {
                // Nowhere clear to drive (a packed crowd): force this pair of
                // hulls apart now, and for the next few ticks, as a last resort.
                mover.steering->yield_retry = static_cast<uint8_t>(movement::tuning().yield_retry_ticks);
                const Fixed push = request.overlap * resolve * half;
                push_x[yielder] += request.away_x * push;
                push_y[yielder] += request.away_y * push;
                push_x[request.other] -= request.away_x * push;
                push_y[request.other] -= request.away_y * push;
            }
        }
    }

    const Fixed max_push = movement::tuning().separation_max_push;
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
        const auto open = [this](Fixed x, Fixed y) {
            return grids_.ground.is_walkable(grids_.ground.to_grid_x(x), grids_.ground.to_grid_y(y));
        };
        const Fixed x = body.pos->x, y = body.pos->y;
        const Fixed pushed_x = x + px, pushed_y = y + py;
        Fixed nx = pushed_x, ny = pushed_y;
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

void Simulation::record_combat_event(CombatEventKind kind, EntityId entity, Fixed vx, Fixed vy) {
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
            (sight_.active ? is_watched(viewer, entity, position->x, position->y)
                            : is_position_visible_to(viewer, position->x, position->y))) {
            audience |= uint8_t(1u << index);
            sequences[index] = ++events_.combat_viewer_sequences[index];
        }
    }
    if (events_.combat.size() == MAX_COMBAT_EVENTS) events_.combat.pop_front();
    events_.combat.push_back({++events_.combat_sequence, tick_, kind, entity,
        data ? data->unit_type : -1, static_cast<int>(owner->faction_id),
        position->x, position->y, vx, vy, is_airborne(entity), audience, sequences});
}

std::vector<CombatPresentationEvent> Simulation::combat_events_after(uint64_t cursor, FactionId viewer) const {
    std::vector<CombatPresentationEvent> result;
    const auto faction = static_cast<unsigned>(viewer);
    if (faction >= FACTION_COUNT) return result;
    for (const auto& event : events_.combat) {
        if (event.viewer_sequences[faction] > cursor && (event.audience & (1u << faction))) {
            auto visible = event;
            visible.sequence = event.viewer_sequences[faction];
            result.push_back(visible);
        }
    }
    return result;
}

void Simulation::record_radio_event(RadioEventKind kind, FactionId listener, Fixed x, Fixed y,
                                    int count, EntityId subject) {
    const auto index = static_cast<size_t>(listener);
    if (index >= FACTION_COUNT) return;
    RadioEvent event{++events_.radio_sequences[index], tick_, kind, listener, x, y};
    for (const EntityId post : {match_.player_post, match_.enemy_post}) {
        const auto* owner = component_manager_.get_component<Faction>(post);
        const auto* position = component_manager_.get_component<Position>(post);
        if (!owner || !position || owner->faction_id != listener) continue;
        event.has_reference = true;
        event.reference_x = position->x;
        event.reference_y = position->y;
    }
    event.count = count;
    event.subject = subject;
    auto& events = events_.radio[index];
    if (events.size() == MAX_RADIO_EVENTS) events.pop_front();
    events.push_back(event);
}

std::vector<RadioEvent> Simulation::radio_events_after(uint64_t cursor, FactionId listener) const {
    std::vector<RadioEvent> result;
    const auto index = static_cast<size_t>(listener);
    if (index >= FACTION_COUNT) return result;
    for (const auto& event : events_.radio[index]) {
        if (event.sequence > cursor) result.push_back(event);
    }
    return result;
}

// Runs on the vision refresh, over aircraft only. A side is told once when
// hostile aircraft enter its own sight, however many there are.
void Simulation::update_air_threat_reports() {
    std::array<int, FACTION_COUNT> counts{};
    std::array<Fixed, FACTION_COUNT> sum_x{}, sum_y{};
    for (const auto entity : component_manager_.entities_with<Aircraft, Position, Faction>(entity_manager_.get_entities())) {
        if (!is_airborne(entity) || get_unit_is_dead(entity)) continue;
        const auto* position = component_manager_.get_component<Position>(entity);
        const auto owner = component_manager_.get_component<Faction>(entity)->faction_id;
        for (size_t side = 0; side < FACTION_COUNT; ++side) {
            const auto viewer = static_cast<FactionId>(side);
            if (viewer == owner || !can_see_sky(viewer, position->x, position->y)) continue;
            ++counts[side];
            sum_x[side] += position->x;
            sum_y[side] += position->y;
        }
    }
    for (size_t side = 0; side < FACTION_COUNT; ++side) {
        auto& threat = events_.air_threats[side];
        if (counts[side] > 0) {
            if (!threat.active) {
                record_radio_event(RadioEventKind::AIR_HOSTILE_INBOUND, static_cast<FactionId>(side),
                                   mow::sim::mul_div(sum_x[side], 1, counts[side]),
                                   mow::sim::mul_div(sum_y[side], 1, counts[side]), counts[side]);
            }
            threat.active = true;
            threat.last_seen_tick = tick_;
        } else if (threat.active && tick_ - threat.last_seen_tick >= kAirThreatClearTicks) {
            threat.active = false;
        }
    }
}

void Simulation::combat_phase() {
    if (!sight_.active) {
        for (auto& observers : observers_.by_side) observers.clear();
        for (const auto id : entity_manager_.get_entities()) {
            const auto* owner = component_manager_.get_component<Faction>(id);
            const auto* health = component_manager_.get_component<Health>(id);
            const auto* sensor = component_manager_.get_component<UnitData>(id);
            const auto* weapon = component_manager_.get_component<Weapon>(id);
            const auto* position = component_manager_.get_component<Position>(id);
            if (!owner || !health || health->is_dead || health->current <= Amount::zero() || !position ||
                (!sensor && !weapon)) continue;
            const size_t index = static_cast<size_t>(owner->faction_id);
            if (index < observers_.by_side.size()) observers_.by_side[index].push_back(id);
        }
        observers_.active = true;
    }
    combat_manager_.update(spatial_grid_, component_manager_);
    observers_.active = false;
    const auto entities = entity_manager_.get_entities();
    for (auto id : entities) {
        const auto* health = component_manager_.get_component<Health>(id);
        if (health && (health->is_dead || health->current <= Amount::zero())) destroy_unit(id);
    }
}

void Simulation::logistics_phase() {
    const auto aircraft = component_manager_.entities_with<Aircraft>(entity_manager_.get_entities());
    // Return orders transfer motion to recovery guidance until touchdown.
    for (auto id : aircraft) {
        auto* plane=component_manager_.get_component<Aircraft>(id);
        if (!plane || plane->status != Aircraft::Status::RETURNING) continue;
        const auto* facility=component_manager_.get_component<RecoveryFacility>(plane->target_base);
        if (!facility || get_unit_is_dead(plane->target_base)) continue;
        // KEPT AT SINGLE PRECISION: the leg home decides the tick the plane is near enough to
        // land. In Fixed, a return the logistics tests pin lands a tick later.
        const Fixed home_x = legacy::held(facility->x), home_y = legacy::held(facility->y);
        const Fixed dx = legacy::held(home_x - plane->x), dy = legacy::held(home_y - plane->y);
        const auto distance = legacy::Single::from_fixed(motion::length(home_x - plane->x, home_y - plane->y));
        const auto pace = legacy::Single::from_fixed(plane->cruise_speed) *
                          legacy::Single::from_int(mow::sim::kTickMilliseconds) / legacy::Single::from_int(1000);
        const auto step = pace < distance ? pace : distance;
        if (distance > legacy::Single() && step > legacy::Single()) {
            plane->x = (legacy::Single::from_fixed(plane->x) + legacy::Single::from_fixed(dx) / distance * step).to_fixed();
            plane->y = (legacy::Single::from_fixed(plane->y) + legacy::Single::from_fixed(dy) / distance * step).to_fixed();
        }
        logistics_manager_.queue_aircraft_for_landing(id,plane->target_base);
    }
    logistics_manager_.update_all();
    logistics_manager_.batch_safe_return_check(aircraft, grids_.ground);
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

void Simulation::economy_phase() {
     refresh_unit_counts();
     for (size_t index = 0; index < FACTION_COUNT; ++index) {
         const auto faction = static_cast<FactionId>(index);
         // An inbound delivery was paid for, so production must leave it a slot.
         const int reserved = (reinforcement_delivery_.state() == ReinforcementDeliveryState::INCOMING &&
             reinforcement_delivery_.owner() == faction ? 1 : 0) + inbound_unit_count(faction);
         production_manager_.set_unit_slots(faction, unit_cap_per_player() - roster_.counts[index] - reserved);
     }
     production_manager_.update_all();
     requisition_manager_.update(production_manager_, *this);
     update_harvesters();
    
    // Spawn units for completed constructions
    auto& completed = production_manager_.get_completed_constructions();
    for (size_t index = 0; index < completed.size(); ++index) {
        const auto& comp = completed[index];
        if (comp.is_structure && comp.structure_type == EARTHWORKS_JOB) {
            for (const auto& claim : sites_.claims) {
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
			constexpr Fixed kUnknownHalf = Fixed::from_int(30);
			const Fixed half_width = rules.footprint_x > Fixed::zero() ? rules.footprint_x / Fixed::from_int(2) : kUnknownHalf;
			const Fixed half_height = rules.footprint_y > Fixed::zero() ? rules.footprint_y / Fixed::from_int(2) : kUnknownHalf;
			grids_.ground.block_world_rectangle(comp.x, comp.y, half_width, half_height);
			evict_ground_units(comp.x, comp.y, half_width, half_height);
			sight_.sources.push_back({comp.faction_id, comp.x, comp.y,
			                           structure_view_range(comp.structure_type), structure_eye_height(comp.structure_type)});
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
        Fixed spawn_x = comp.x;
        Fixed spawn_y = comp.y;
        if (theater_.water_rules && !arriving_aircraft && !naval_unit && !is_land_position(spawn_x, spawn_y)) {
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
        const Fixed rally_x = arriving_aircraft ? grids_.ground.west_centre() - grids_.ground.cell_extent()
            : naval_unit ? spawn_x : spawn_x + Fixed::from_int(5 + static_cast<std::int64_t>(index) * 3);
        // Arriving winged aircraft enter well north/south of their runway,
        // already flying east. Recon flights retain their existing ingress.
        const bool runway_ferry = arriving_aircraft && proto->second.recon_loiter_ticks == 0;
        if (runway_ferry) {
            Fixed field_x, field_y;
            if (territorial_control_.get_active_installation_position(comp.faction_id, InstallationType::AIRFIELD, field_x, field_y)) {
                const int ingress = balance_rules().air.ferry_ingress_offset_meters;
                spawn_y = field_y + Fixed::from_int(field_y >= Fixed::zero() ? ingress : -ingress);
            }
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
                if (proto->second.recon_loiter_ticks > 0) {
                    // The flight plan covers the whole trip, so there is no base
                    // to return to and no airborne limit to crash against.
                    aircraft->mission = Aircraft::Mission::RECON;
                    aircraft->max_airborne_ticks = 0;
                    aircraft->fuel_consumption_rate = Amount::zero();
                    aircraft->material_consumption_rate = Amount::zero();
                }
            }
            const bool flight_plan = proto->second.recon_loiter_ticks > 0;
            Fixed destination_x = flight_plan
                ? mow::sim::clamp(comp.x, grids_.ground.west_centre(), grids_.ground.east_centre()) : comp.x;
            Fixed destination_y = flight_plan
                ? mow::sim::clamp(comp.y, grids_.ground.north_centre(), grids_.ground.south_centre()) : comp.y;
            if (!flight_plan) {
                // A ferried aircraft flies to its own airfield and lands there. update_ferry_flights
                // compares FerryFlight's airfield for equality, so both take the territory's
                // position as it is.
                Fixed field_x, field_y;
                if (territorial_control_.get_active_installation_position(comp.faction_id, InstallationType::AIRFIELD, field_x, field_y)) {
                    destination_x = field_x;
                    destination_y = field_y;
                }
                auto& flight = orders_.ferry_flights[static_cast<EntityId>(spawned_id)];
                flight = {};
                flight.airfield_x = destination_x;
                flight.airfield_y = destination_y;
                // Entering due east.
                flight.approach.emplace(rally_x, spawn_y, motion::Angle::from_raw(0x40000000u),
                                        destination_x, destination_y, proto->second.speed);
            }
            if (flight_plan) {
                orders_.recon_flights[static_cast<EntityId>(spawned_id)] = {destination_x, destination_y, proto->second.recon_loiter_ticks};
            }
            move_unit(static_cast<EntityId>(spawned_id), destination_x, destination_y);
        }
    }
    production_manager_.clear_completed_constructions();
    deliver_inbound_forces();
}

void Simulation::update_harvesters() {
    auto harvesters = component_manager_.entities_with<Harvester>(entity_manager_.get_entities());
    
    for (auto entity_id : harvesters) {
        auto* harvester = component_manager_.get_component<Harvester>(entity_id);
        if (!harvester) continue;
        
        production_manager_.extract_resource(harvester->node_id);
    }
}

void Simulation::update_roads() {
    for (const auto& completed_road : road_network_.update()) {
        apply_completed_road(completed_road);
    }
}

void Simulation::update_control_points() {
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
        control_point_battle_.update(unit_presence);
    }
}

void Simulation::update_reinforcements() {
    // The delivery opens by itself when its side has a completed airfield. Until then each tick
    // leaves it saying an airfield is required. Once it is open it is left alone, since
    // configuring it again would cancel a delivery under way.
    if (delivery_rule_.enabled) {
        const ReinforcementDeliveryState state = reinforcement_delivery_.state();
        if (state == ReinforcementDeliveryState::INACTIVE || state == ReinforcementDeliveryState::REJECTED) {
            configure_reinforcement_delivery(Fixed::zero(), Fixed::zero(), delivery_rule_.radius,
                                             static_cast<FactionId>(delivery_rule_.faction));
        }
    }
    if (reinforcement_delivery_.update()) {
        const auto& package = reinforcement_delivery_.package();
        // Aircraft land at the selected airfield. Ground cargo deploys at a
        // deterministic egress point just beyond its runway footprint.
        const Fixed egress = balance_rules().reinforcement.deploy_egress;
        const Fixed deploy_x = reinforcement_delivery_.selected_x();
        Fixed deploy_y = reinforcement_delivery_.selected_y() + egress;
        if (!grids_.ground.is_walkable(grids_.ground.to_grid_x(deploy_x),
                                      grids_.ground.to_grid_y(deploy_y))) {
            deploy_y = reinforcement_delivery_.selected_y() - egress;
        }
        create_unit_with_type(deploy_x, deploy_y, package.unit_type, reinforcement_delivery_.owner());
    }
}

void Simulation::begin_match(EntityId player_post, EntityId enemy_post) {
    match_.player_post = player_post;
    match_.enemy_post = enemy_post;
    match_.result = -1;
    match_.victory_reason = 0;
    match_.key_sites.clear();
    match_.key_sites_required = 0;
    match_.key_site_hold_ticks_required = 0;
    match_.key_sites_held.fill(0);
    match_.key_site_hold_ticks.fill(0);
    if (const auto* owner = component_manager_.get_component<Faction>(player_post)) match_.player_faction = owner->faction_id;
    if (const auto* owner = component_manager_.get_component<Faction>(enemy_post)) match_.enemy_faction = owner->faction_id;
    match_.start_tick = tick_;
    match_record_.begin(tick_, Fixed::from_int(command_position_scale_));
    match_record_.set_info("ai_doctrine", ai_manager_->doctrine().key);
    match_record_.set_info("ai_difficulty", ai_manager_->difficulty().key);
    match_record_.set_info("player_post", std::to_string(player_post));
    match_record_.set_info("enemy_post", std::to_string(enemy_post));
    for (const EntityId post : {player_post, enemy_post}) {
        const auto* position = component_manager_.get_component<Position>(post);
        const auto* faction = component_manager_.get_component<Faction>(post);
        if (position && faction) sight_.sources.push_back({faction->faction_id, position->x, position->y,
                                                            balance_rules().structures.observers.command_post_view_range, balance_rules().structures.observers.command_post_eye_height});
    }
    configure_sight_grids();
    sample_sight_terrain();
    sight_.active = true;
    combat_manager_.set_sight_check([this](FactionId faction, EntityId target) { return is_visible_to(faction, target); });
    refresh_vision();
}

bool Simulation::configure_key_site_victory(const std::vector<EntityId>& sites, int required, uint32_t hold_ticks) {
    if (match_.player_post == INVALID_ENTITY || match_.result != -1 || sites.empty() ||
        required <= 0 || required > static_cast<int>(sites.size()) || hold_ticks == 0 ||
        match_.player_faction == match_.enemy_faction) return false;
    std::vector<EntityId> unique = sites;
    std::sort(unique.begin(), unique.end());   // total-order: plain ids, equal ones cannot be told apart
    if (std::adjacent_find(unique.begin(), unique.end()) != unique.end()) return false;
    for (const auto id : unique) {
        if (!production_manager_.resource_nodes().contains(id)) return false;
    }
    match_.key_sites = std::move(unique);
    match_.key_sites_required = required;
    match_.key_site_hold_ticks_required = hold_ticks;
    match_.key_sites_held.fill(0);
    match_.key_site_hold_ticks.fill(0);
    match_record_.set_info("key_site_victory", std::to_string(required) + "/" +
        std::to_string(sites.size()) + " for " + std::to_string(hold_ticks) + " ticks");
    return true;
}

void Simulation::configure_sight_grids() {
    // (A theatre that was never sized is sight-mapped at 40 km.)
    const Fixed width = theater_.width > Fixed::zero() ? theater_.width : Fixed::from_int(40000);
    const Fixed height = theater_.height > Fixed::zero() ? theater_.height : Fixed::from_int(40000);
    sight_.vision.configure(width, height);
    sight_.intel.configure(width, height);
}

void Simulation::sample_sight_terrain() {
    // KEPT AT SINGLE PRECISION: the sight grids hold each height as a float did, which rounds the
    // last places of ground above 256 m. What is lit over real ground is pinned, and turns on it.
    const auto at = [this](Fixed x, Fixed y) { return transport::single_rounded(terrain_.height_at(x, y)); };
    sight_.vision.sample_terrain(at);
    sight_.intel.sample_terrain(at);
    sight_.terrain_revision = terrain_.revision();
}

bool Simulation::is_airborne(EntityId entity) const {
    const auto* aircraft = component_manager_.get_component<Aircraft>(entity);
    return aircraft && aircraft->status != Aircraft::Status::ON_GROUND && aircraft->status != Aircraft::Status::CRASHED;
}

bool Simulation::is_watched(FactionId faction, EntityId entity, Fixed x, Fixed y) const {
    return is_airborne(entity) ? can_see_sky(faction, x, y) : can_see(faction, x, y);
}

bool Simulation::has_unit_near(FactionId faction, Fixed x, Fixed y, Fixed radius) const {
    for (const auto entity : spatial_grid().query_in_region(x, y, radius)) {
        const auto* owner = component_manager_.get_component<Faction>(entity);
        const auto* position = component_manager_.get_component<Position>(entity);
        if (!owner || owner->faction_id != faction || !position || is_airborne(entity)) continue;
        if (motion::within(position->x - x, position->y - y, radius)) return true;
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

void Simulation::update_recon_flights() {
    const AirRules& air = balance_rules().air;
    const Fixed map_edge = grids_.ground.west_centre();
    std::vector<EntityId> finished;
    for (auto& [plane, flight] : orders_.recon_flights) {
        const auto* position = component_manager_.get_component<Position>(plane);
        if (!position || get_unit_is_dead(plane)) {
            finished.push_back(plane);
            continue;
        }
        if (flight.leaving) {
            if (position->x <= map_edge + grids_.ground.cell_extent()) {
                destroy_unit(plane);
                finished.push_back(plane);
            }
            continue;
        }
        if (!flight.on_station) {
            if (!motion::within(flight.x - position->x, flight.y - position->y, air.recon_station_radius)) continue;
            flight.on_station = true;
            flight.next_leg_tick = tick_;
        }
        if (flight.loiter_ticks_left > 0) --flight.loiter_ticks_left;
        if (flight.loiter_ticks_left == 0) {
            flight.leaving = true;
            move_unit(plane, map_edge, position->y);
        } else if (tick_ >= flight.next_leg_tick) {
            constexpr std::array<std::array<int, 2>, 4> kLegs{{{1, 0}, {0, 1}, {-1, 0}, {0, -1}}};
            const auto& leg = kLegs[static_cast<size_t>(flight.leg++ % 4)];
            move_unit(plane, flight.x + Fixed::from_int(air.recon_leg_meters * leg[0]),
                      flight.y + Fixed::from_int(air.recon_leg_meters * leg[1]));
            flight.next_leg_tick = tick_ + air.recon_leg_ticks;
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
    aircraft->airborne_ticks = 0;
    aircraft->max_airborne_ticks = prototype->second.max_airborne_ticks;
    aircraft->fuel_consumption_rate = prototype->second.energy_consumption_rate;
    aircraft->material_consumption_rate = prototype->second.material_consumption_rate;
}

bool Simulation::nearest_friendly_airfield(FactionId faction, Fixed x, Fixed y, Fixed& ax, Fixed& ay) const {
    return territorial_control_.get_active_installation_position_near(
        faction, InstallationType::AIRFIELD, x, y, std::nullopt, ax, ay);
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
    Fixed ax, ay;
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
    const AirRules& air = balance_rules().air;
    // The sums are single precision, as they have always been: they decide the tick a plane turns.
    const legacy::Single reserve_fraction = legacy::Single::from_ratio(air.return_reserve_factor.raw(), Amount::kOneRaw);
    for (const auto plane : component_manager_.entities_with<Aircraft>(entity_manager_.get_entities())) {
        const auto* aircraft = component_manager_.get_component<Aircraft>(plane);
        const auto* position = component_manager_.get_component<Position>(plane);
        const auto* owner = component_manager_.get_component<Faction>(plane);
        if (!aircraft || !position || !owner || aircraft->status != Aircraft::Status::AIRBORNE ||
            aircraft->type != Aircraft::Type::CONVENTIONAL || aircraft->mission == Aircraft::Mission::RECON ||
            orders_.ferry_flights.contains(plane) || aircraft->cruise_speed <= Fixed::zero()) continue;
        Fixed ax, ay;
        if (!nearest_friendly_airfield(owner->faction_id, position->x, position->y, ax, ay)) continue;
        // Reserve for the curved approach, straight final and rollout too.
        // A straight-line estimate sent fighters home too late to fly a circuit.
        const auto distance = legacy::Single::from_fixed(motion::length(
            transport::single_rounded(ax) - position->x, transport::single_rounded(ay) - position->y));
        const legacy::Single cruise = legacy::Single::from_fixed(aircraft->cruise_speed);
        const legacy::Single most = transport::single_whole(air.return_approach_speed);
        const legacy::Single approach = most < cruise ? most : cruise;
        const legacy::Single seconds = (distance + legacy::Single::from_fixed(air.return_reserve_distance)) / approach +
                                       transport::single_whole(air.return_pattern_seconds);
        const legacy::Single with_margin = seconds * reserve_fraction + transport::single_whole(air.return_reserve_seconds);
        const Fixed reserve = with_margin.to_fixed();
        const bool low_fuel = aircraft->fuel <= mow::sim::times(aircraft->fuel_consumption_rate, reserve);
        const bool low_material = aircraft->material_consumption_rate > Amount::zero() &&
            aircraft->material <= mow::sim::times(aircraft->material_consumption_rate, reserve);
        const bool low_time = aircraft->max_airborne_ticks > 0 &&
            single_ms_of_ticks(aircraft->max_airborne_ticks) - single_ms_of_ticks(aircraft->airborne_ticks) <=
                with_margin * transport::single_whole(1000);
        if (low_fuel || low_material || low_time) begin_airfield_return(plane);
    }
}

void Simulation::update_ferry_flights() {
    std::vector<EntityId> departed;
    const Fixed map_edge = grids_.ground.west_centre();
    std::vector<EntityId> finished;
    for (auto& [plane, flight] : orders_.ferry_flights) {
        auto* position = component_manager_.get_component<Position>(plane);
        auto* aircraft = component_manager_.get_component<Aircraft>(plane);
        const auto* owner = component_manager_.get_component<Faction>(plane);
        if (flight.landed && aircraft && aircraft->status == Aircraft::Status::ON_GROUND && !get_unit_is_dead(plane)) continue;
        if (flight.taxiing && position && aircraft && flight.approach && !get_unit_is_dead(plane)) {
            // Follow the paved runway, end link, parallel taxiway and apron.
            // A slot is reserved until this aircraft takes off or is destroyed.
            // The taxi's places and its steps are single-precision sums: they decide the tick the
            // aircraft is parked.
            const auto from = [](Fixed base, int metres) { return legacy::held(base + Fixed::from_int(metres)); };
            // Heading zero or short of one radian: the rollout ran toward +y.
            const int side = motion::radians_of(flight.approach->pose.heading) < Fixed::one() ? 1 : -1;
            const Fixed runway_x = legacy::held(flight.airfield_x + kAirfieldRunwayOffsetX);
            const Fixed slot_y = from(from(flight.airfield_y, -94), 28 * (flight.parking_slot % 7));
            const Fixed slot_x = from(from(flight.airfield_x, 43), 27 * (flight.parking_slot / 7));
            const std::array<std::pair<Fixed, Fixed>, 4> route{{
                {runway_x, from(flight.airfield_y, side * 291)},
                {from(flight.airfield_x, 12), from(flight.airfield_y, side * 291)},
                {from(flight.airfield_x, 12), slot_y},
                {slot_x, slot_y}
            }};
            // One tick at 8 m/s, and a millimetre of slack.
            legacy::Single remaining = legacy::Single::from_ratio(8 * mow::sim::kTickMilliseconds, 1000);
            const legacy::Single slack = legacy::Single::from_ratio(1, 1000);
            while (remaining > legacy::Single() && flight.taxi_leg < route.size()) {
                const auto [tx, ty] = route[flight.taxi_leg];
                const Fixed dx = legacy::held(tx - position->x), dy = legacy::held(ty - position->y);
                const auto distance = legacy::Single::from_fixed(motion::length(dx, dy));
                if (distance <= remaining + slack) {
                    position->x = tx;
                    position->y = ty;
                    remaining = remaining - distance;
                    ++flight.taxi_leg;
                } else {
                    position->x = (legacy::Single::from_fixed(position->x) +
                                   legacy::Single::from_fixed(dx) / distance * remaining).to_fixed();
                    position->y = (legacy::Single::from_fixed(position->y) +
                                   legacy::Single::from_fixed(dy) / distance * remaining).to_fixed();
                    remaining = legacy::Single();
                }
                flight.approach->pose.heading = mow::sim::atan2(dx, dy);
            }
            position->z = terrain_.height_at(position->x, position->y);
            aircraft->x = position->x;
            aircraft->y = position->y;
            flight.approach->pose.x = position->x;
            flight.approach->pose.y = position->y;
            flight.approach->pose.altitude = Fixed::zero();
            flight.approach->pose.speed = Fixed::from_int(flight.taxi_leg < route.size() ? 8 : 0);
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
                aircraft->airborne_ticks = 0;
            }
            continue;
        }
        if (!position || !aircraft || !owner || get_unit_is_dead(plane) ||
            aircraft->status != Aircraft::Status::AIRBORNE) {
            finished.push_back(plane);
            continue;
        }
        Fixed field_x, field_y;
        const bool have_airfield = !flight.leaving &&
            nearest_friendly_airfield(owner->faction_id, position->x, position->y, field_x, field_y);
        const Fixed airfield_x = field_x, airfield_y = field_y;
        if (!have_airfield && flight.sortie) {
            finished.push_back(plane);  // nowhere to land: back to orbiting
            continue;
        }
        if (!have_airfield) {
            // No airfield to land on: keep flying out of the theatre rather than loiter.
            flight.leaving = true;
            if (position->x <= map_edge + grids_.ground.cell_extent()) {
                departed.push_back(plane);
                finished.push_back(plane);
            } else if (orders_.move_targets.find(plane) == orders_.move_targets.end()) {
                move_unit(plane, map_edge, position->y);
            }
            continue;
        }
        if (!flight.approach || flight.airfield_x != airfield_x || flight.airfield_y != airfield_y) {
            const auto* data = component_manager_.get_component<UnitData>(plane);
            // A plane ferried in enters due east.
            const motion::Angle heading = flight.sortie ? get_unit_heading(plane) : motion::Angle::from_raw(0x40000000u);
            flight.approach.emplace(position->x, position->y, heading, airfield_x, airfield_y,
                                    data ? data->speed : aircraft->cruise_speed);
            flight.airfield_x = airfield_x;
            flight.airfield_y = airfield_y;
            orders_.air_orbits.erase(plane);
            orders_.move_targets.erase(plane);
            orders_.queued_moves.erase(plane);
        }
        flight.approach->advance();
        const auto& pose = flight.approach->pose;
        position->x = pose.x;
        position->y = pose.y;
        position->z = terrain_.height_at(pose.x, pose.y) + pose.altitude;
        aircraft->x = pose.x;
        aircraft->y = pose.y;
        if (auto* velocity = component_manager_.get_component<Velocity>(plane)) {
            velocity->x = mow::sim::sin(pose.heading) * pose.speed;
            velocity->y = mow::sim::cos(pose.heading) * pose.speed;
            velocity->z = Fixed::zero();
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
            aircraft->airborne_ticks = 0;
        }
    }
    for (const auto plane : finished) orders_.ferry_flights.erase(plane);
    for (const auto plane : departed) destroy_unit(plane);
}

void Simulation::update_sightings(FactionId faction) {
    auto& log = sight_.sightings[static_cast<size_t>(faction)];
    for (auto& [id, sighting] : log) {
        (void)id;
        sighting.in_view = false;
    }
    for (const auto entity : seen_enemies(faction)) {
        if (component_manager_.get_component<Aircraft>(entity)) continue;
        const auto* position = component_manager_.get_component<Position>(entity);
        const auto* data = component_manager_.get_component<UnitData>(entity);
        // Command posts carry generic unit data, but a found one stays found.
        const bool mobile = data && data->speed > Fixed::zero() && entity != match_.player_post && entity != match_.enemy_post;
        log[entity] = {position->x, position->y, data ? data->unit_type : -1, tick_, mobile, true};
    }
    for (auto it = log.begin(); it != log.end();) {
        const auto& sighting = it->second;
        const bool seen_gone = !sighting.in_view && get_unit_is_dead(it->first) && can_see(faction, sighting.x, sighting.y);
        const bool checked = !sighting.in_view && can_see(faction, sighting.x, sighting.y) &&
                             has_unit_near(faction, sighting.x, sighting.y, balance_rules().sight.sighting_checked_radius);
        const bool stale = !sighting.in_view && sighting.mobile && tick_ - sighting.tick > balance_rules().sight.sighting_memory_ticks;
        it = seen_gone || checked || stale ? log.erase(it) : std::next(it);
    }
}

void Simulation::refresh_vision() {
    if (sight_.terrain_revision != terrain_.revision()) sample_sight_terrain();
    sight_.vision.clear();
    sight_.intel.clear();
    for (const auto& source : sight_.sources) sight_.vision.reveal(source.faction, source.x, source.y, source.radius, source.eye_height);
    for (const auto entity : component_manager_.entities_with<Position, Faction>(entity_manager_.get_entities())) {
        const auto* sensor = component_manager_.get_component<UnitData>(entity);
        const auto* health = component_manager_.get_component<Health>(entity);
        if (!sensor || (sensor->view_range <= Fixed::zero() && sensor->intel_range <= Fixed::zero()) ||
            (health && (health->is_dead || health->current <= Amount::zero()))) continue;
        const auto* position = component_manager_.get_component<Position>(entity);
        const Fixed at_x = position->x, at_y = position->y;
        sight_.intel.reveal(component_manager_.get_component<Faction>(entity)->faction_id,
                          at_x, at_y, sensor->intel_range,
                          is_airborne(entity) ? balance_rules().structures.observers.aircraft_eye_height : balance_rules().structures.observers.ground_eye_height);
        sight_.vision.reveal(component_manager_.get_component<Faction>(entity)->faction_id, at_x, at_y, sensor->view_range,
                           is_airborne(entity) ? balance_rules().structures.observers.aircraft_eye_height : balance_rules().structures.observers.ground_eye_height);
    }
    for (const EntityId post : {match_.player_post, match_.enemy_post}) {
        const auto* faction = component_manager_.get_component<Faction>(post);
        if (faction) update_sightings(faction->faction_id);
    }
    // Radar grants current anonymous contacts, not identity, sight or a lock.
    for (size_t side = 0; side < sight_.radar_contacts.size(); ++side) {
        auto& contacts = sight_.radar_contacts[side];
        contacts.clear();
        std::set<std::pair<int, int>> cells;
        const auto faction = static_cast<FactionId>(side);
        for (const auto entity : entity_manager_.get_entities()) {
            const auto* owner = component_manager_.get_component<Faction>(entity);
            const auto* position = component_manager_.get_component<Position>(entity);
            if (!owner || !position || owner->faction_id == faction || get_unit_is_dead(entity) ||
                is_watched(faction, entity, position->x, position->y)) continue;
            const Fixed at_x = position->x, at_y = position->y;
            const bool detected = is_airborne(entity) ? sight_.intel.visible_in_sky(faction, at_x, at_y)
                                                      : sight_.intel.visible(faction, at_x, at_y);
            if (detected) cells.emplace(static_cast<int>(motion::grid_cell(position->x, VisionMap::kCellSize)),
                                        static_cast<int>(motion::grid_cell(position->y, VisionMap::kCellSize)));
        }
        for (const auto& [x,y] : cells) contacts.push_back({Fixed::from_int(x * 100 + 50), Fixed::from_int(y * 100 + 50)});
    }
    update_air_threat_reports();
    ++sight_.revision;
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
    std::sort(seen.begin(), seen.end());   // total-order: entity ids are unique
    return seen;
}

void Simulation::record_external_action(std::string name, std::vector<std::optional<Amount>> args) {
    match_record_.add_action(tick_, std::move(name), std::move(args));
}

void Simulation::play_back_commands(std::vector<InputCommand> commands) {
    std::stable_sort(commands.begin(), commands.end(), [](const InputCommand& a, const InputCommand& b) { return a.tick_id < b.tick_id; });
    playback_.orders = std::move(commands);
    playback_.cursor = 0;
}

// Orders that ran at this tick go back into the queue in their original order,
// so formations regroup exactly as they did.
void Simulation::feed_playback() {
    std::vector<InputCommand> due;
    while (playback_.cursor < playback_.orders.size() && playback_.orders[playback_.cursor].tick_id <= tick_) {
        if (playback_.orders[playback_.cursor].tick_id == tick_) due.push_back(playback_.orders[playback_.cursor]);
        ++playback_.cursor;
    }
    if (!due.empty()) command_manager_.inject_local_commands(due);
}

uint64_t Simulation::state_hash() const {
    uint64_t hash = 1469598103934665603ull;
    // FNV-1a over each figure as a 64-bit whole number, its low byte first: the value, never the way
    // this machine or this build lays it out. Fixed and Amount figures go in as their raw counts.
    const auto mix = [&hash](std::int64_t value) {
        auto bits = static_cast<std::uint64_t>(value);
        for (int byte = 0; byte < 8; ++byte, bits >>= 8) {
            hash ^= bits & 255u;
            hash *= 1099511628211ull;
        }
    };
    mix(tick_);
    auto entities = entity_manager_.get_entities();
    std::sort(entities.begin(), entities.end());   // total-order: entity ids are unique
    for (const EntityId entity : entities) {
        mix(entity);
        if (const auto* faction = component_manager_.get_component<Faction>(entity)) mix(static_cast<std::int64_t>(faction->faction_id));
        if (const auto* position = component_manager_.get_component<Position>(entity)) {
            mix(position->x.raw());
            mix(position->y.raw());
        }
        if (const auto* health = component_manager_.get_component<Health>(entity)) {
            mix(health->current.raw());
            mix(health->is_dead ? 1 : 0);
        }
    }
    for (const FactionId faction : {FactionId::ELITE_PRECISION, FactionId::MASS_WARFARE, FactionId::INDUSTRIAL_EXPERIMENTAL}) {
        if (const auto* resources = production_manager_.tactical_resources(production_manager_.faction_storage(faction))) {
            mix(resources->materials.current.raw());
            mix(resources->fuel.current.raw());
        }
    }
    for (const auto& [id, node] : power_grid_.nodes()) {
        mix(id);
        mix(node.owner);
    }
    for (const auto& [id, line] : power_grid_.lines()) {
        mix(id);
        mix(line.owner);
        mix(line.intact ? 1 : 0);
        mix(line.repair_ticks_left);
    }
    mix(match_.result);
    mix(match_.victory_reason);
    for (const auto held : match_.key_sites_held) mix(held);
    for (const auto ticks : match_.key_site_hold_ticks) mix(ticks);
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
        if (data->speed > Fixed::zero() && component_manager_.get_component<Weapon>(entity) &&
            entity != match_.player_post && entity != match_.enemy_post) {
            ++summary.fighters;
            summary.army_x += position->x;
            summary.army_y += position->y;
        }
    }
    for (size_t index = 0; index < sample.factions.size(); ++index) {
        auto& summary = sample.factions[index];
        if (summary.fighters > 0) {
            summary.army_x /= Fixed::from_int(summary.fighters);
            summary.army_y /= Fixed::from_int(summary.fighters);
        }
        if (const auto* resources = production_manager_.tactical_resources(production_manager_.faction_storage(static_cast<FactionId>(index)))) {
            summary.materials = resources->materials.current;
        }
    }
    return sample;
}

void Simulation::record_match_tick() {
    if (!match_record_.recording()) return;
    for (size_t faction = 0; faction < sight_.sightings.size(); ++faction) {
        if (!sight_.sightings[faction].empty()) match_record_.note_first_contact(faction, tick_);
    }
    if (tick_ % MatchRecord::kHashEveryTicks == 0) match_record_.add_hash(tick_, state_hash());
    if (tick_ % MatchRecord::kSampleEveryTicks == 0) match_record_.add_sample(sample_factions());
    if (match_.result != -1) {
        match_record_.add_hash(tick_, state_hash());
        match_record_.add_sample(sample_factions());
        match_record_.finish(tick_, match_.result, match_ticks());
    }
}

void Simulation::update_match_result() {
    if (match_.result != -1 || match_.player_post == INVALID_ENTITY) return;
    const bool player_lost = get_unit_is_dead(match_.player_post);
    const bool enemy_lost = get_unit_is_dead(match_.enemy_post);
    if (player_lost || enemy_lost) {
        match_.result = player_lost == enemy_lost ? 2 : player_lost ? 1 : 0;
        match_.victory_reason = 0;
        return;
    }
    if (match_.key_sites.empty()) return;
    match_.key_sites_held.fill(0);
    const auto count_owned = [this](EntityId id, int owner) {
        if (owner >= 0 && static_cast<size_t>(owner) < match_.key_sites_held.size() &&
            std::binary_search(match_.key_sites.begin(), match_.key_sites.end(), id))
            ++match_.key_sites_held[static_cast<size_t>(owner)];
    };
    for (const auto& site : material_sites()) count_owned(site.id, site.owner);
    for (const auto& depot : fuel_depots()) count_owned(depot.id, depot.owner);
    for (const auto faction : {match_.player_faction, match_.enemy_faction}) {
        const size_t index = static_cast<size_t>(faction);
        if (index >= match_.key_site_hold_ticks.size()) continue;
        match_.key_site_hold_ticks[index] = match_.key_sites_held[index] >= match_.key_sites_required
            ? match_.key_site_hold_ticks[index] + 1 : 0;
    }
    const bool player_held = match_.key_site_hold_ticks[static_cast<size_t>(match_.player_faction)] >= match_.key_site_hold_ticks_required;
    const bool enemy_held = match_.key_site_hold_ticks[static_cast<size_t>(match_.enemy_faction)] >= match_.key_site_hold_ticks_required;
    if (player_held || enemy_held) {
        match_.result = player_held == enemy_held ? 2 : player_held ? 0 : 1;
        match_.victory_reason = 1;
    }
}

void Simulation::update_fuel_supply() {
    update_site_captures();
    std::erase_if(fuel_.captures, [this](const FuelCapture& capture) {
        const auto depot = production_manager_.resource_nodes().find(capture.depot);
        const auto* position = component_manager_.get_component<Position>(capture.unit);
        const auto* faction = component_manager_.get_component<Faction>(capture.unit);
        const auto* health = component_manager_.get_component<Health>(capture.unit);
        if (depot == production_manager_.resource_nodes().end() || !position || !faction ||
            (health && health->is_dead)) return true;
        const Fixed depot_x = depot->second.x, depot_y = depot->second.y;
        if (motion::within(depot_x - position->x, depot_y - position->y, balance_rules().fuel.depot_capture_radius)) {
            // Both sides know this without sight: one is standing on the depot
            // and the other has just stopped receiving its fuel.
            const EntityId previous = production_manager_.fuel_depot_holder(capture.depot);
            if (previous != production_manager_.faction_storage(faction->faction_id)) {
                record_radio_event(RadioEventKind::FUEL_DEPOT_SECURED, faction->faction_id, depot_x, depot_y,
                                   1, capture.depot);
                for (size_t side = 0; side < FACTION_COUNT && previous != INVALID_ENTITY; ++side) {
                    if (production_manager_.faction_storage(static_cast<FactionId>(side)) == previous) {
                        record_radio_event(RadioEventKind::FUEL_DEPOT_LOST, static_cast<FactionId>(side), depot_x,
                                           depot_y, 1, capture.depot);
                    }
                }
            }
            production_manager_.assign_fuel_depot(capture.depot, production_manager_.faction_storage(faction->faction_id), true);
            return true;
        }
        const auto target = orders_.move_targets.find(capture.unit);
        return target == orders_.move_targets.end() ||
            !motion::within(depot_x - target->second.arrival.x, depot_y - target->second.arrival.y,
                            balance_rules().fuel.depot_capture_radius);
    });

    std::erase_if(fuel_.shipments, [this](FuelShipment& shipment) {
        auto& reason = fuel_.reasons[static_cast<size_t>(shipment.faction)];
        const auto* position = component_manager_.get_component<Position>(shipment.transport);
        if (!position || get_unit_is_dead(shipment.transport)) {
            reason = shipment.port_id != 0 ? "FUEL SHIPMENT SUNK" : "FUEL SHIPMENT SHOT DOWN";
            if (shipment.port_id != 0) ++transport_.ships_lost[static_cast<size_t>(shipment.faction)];
            return true;
        }
        if (shipment.port_id != 0) {
            const Port* port = port_network_.port(shipment.port_id);
            if (!port) return true;
            const auto distance = legacy::Single::from_fixed(motion::length(
                transport::single_rounded(port->berth_x) - position->x,
                transport::single_rounded(port->berth_y) - position->y));
            const auto* ship = component_manager_.get_component<UnitData>(shipment.transport);
            const auto berth_reach = legacy::Single::from_fixed(balance_rules().ports.berth_radius);
            shipment.remaining_ticks = transport::estimate_ticks(distance - berth_reach, transport::speed_at_least_one(
                ship ? legacy::Single::from_fixed(ship->speed) : transport::single_whole(20)));
            // The ship waits at the berth until its side holds the port.
            if (distance > berth_reach || port->owner != static_cast<int>(shipment.faction) || port->destroyed) return false;
            destroy_unit(shipment.transport);
            production_manager_.update_storage(production_manager_.faction_storage(shipment.faction), Amount::zero(), balance_rules().fuel.shipment_load);
            reason = "FUEL SHIPMENT DELIVERED";
            return true;
        }
        const auto distance = legacy::Single::from_fixed(motion::length(
            shipment.x - position->x, shipment.y - position->y));
        const auto* data = component_manager_.get_component<UnitData>(shipment.transport);
        const auto landing = legacy::Single::from_fixed(balance_rules().fuel.shipment_landing_radius);
        shipment.remaining_ticks = transport::estimate_ticks(distance - landing, transport::speed_at_least_one(
            data ? legacy::Single::from_fixed(data->speed) : transport::single_whole(90)));
        if (distance > landing) return false;
        // Landed: the aircraft is unloaded and leaves the theatre.
        destroy_unit(shipment.transport);
        if (territorial_control_.active_installation_count(shipment.faction, InstallationType::AIRFIELD) == 0) {
            reason = "FUEL SHIPMENT LOST // NO AIRFIELD";
            return true;
        }
        production_manager_.update_storage(production_manager_.faction_storage(shipment.faction), Amount::zero(), balance_rules().fuel.shipment_load);
        reason = "FUEL SHIPMENT DELIVERED";
        return true;
    });
}

std::string Simulation::fuel_shipment_refusal(FactionId player, bool by_sea) const {
    if (fuel_shipment(player)) return "FUEL SHIPMENT ALREADY INBOUND";
    Fixed x, y;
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
    if (funds.fuel.capacity - funds.fuel.current < balance_rules().fuel.shipment_load) return "FUEL STORAGE FULL";
    if (!by_sea && !cargo_aircraft_type(player)) return "NO CARGO AIRCRAFT";
    if (at_unit_cap(player)) return "UNIT CAP REACHED";
    if (funds.materials.current < balance_rules().fuel.shipment_material_cost) return "INSUFFICIENT MATERIALS";
    return {};
}

bool Simulation::request_fuel_shipment(FactionId player) {
    auto& reason = fuel_.reasons[static_cast<size_t>(player)];
    if (fuel_shipment(player)) {
        reason = "FUEL SHIPMENT ALREADY INBOUND";
        return false;
    }
    Fixed field_x, field_y;
    if (!territorial_control_.get_active_installation_position(player, InstallationType::AIRFIELD, field_x, field_y)) {
        reason = "AIRFIELD REQUIRED FOR FUEL SHIPMENTS";
        return false;
    }
    const auto storage = production_manager_.storages().find(production_manager_.faction_storage(player));
    if (storage == production_manager_.storages().end()) return false;
    const auto& funds = storage->second.tactical;
    if (funds.fuel.capacity - funds.fuel.current < balance_rules().fuel.shipment_load) {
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
    if (funds.materials.current < balance_rules().fuel.shipment_material_cost ||
        !production_manager_.deduct_faction_resources(player, balance_rules().fuel.shipment_material_cost, Amount::zero())) {
        reason = "INSUFFICIENT MATERIALS";
        return false;
    }
    // The cargo aircraft enters at the west map edge level with its airfield and
    // flies straight there, so anything under its path can shoot at it.
    const EntityId transport = launch_cargo_aircraft(player, field_x, field_y);
    if (transport == INVALID_ENTITY) {
        production_manager_.update_storage(production_manager_.faction_storage(player), balance_rules().fuel.shipment_material_cost, Amount::zero());
        reason = "UNIT CAP REACHED";
        return false;
    }
    const Fixed bound_x = transport::single_rounded(field_x), bound_y = transport::single_rounded(field_y);
    const uint32_t total = transport::estimate_ticks(
        legacy::Single::from_fixed(field_x) - transport_entry_x() - legacy::Single::from_fixed(balance_rules().fuel.shipment_landing_radius),
        legacy::Single::from_fixed(get_unit_prototypes().at(*cargo).speed));
    fuel_.shipments.push_back({player, bound_x, bound_y, total, transport, total});
    reason = "FUEL SHIPMENT INBOUND";
    return true;
}

bool Simulation::request_sea_fuel_shipment(FactionId player) {
    auto& reason = fuel_.reasons[static_cast<size_t>(player)];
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
    if (funds.fuel.capacity - funds.fuel.current < balance_rules().fuel.shipment_load) {
        reason = "FUEL STORAGE FULL";
        return false;
    }
    if (at_unit_cap(player)) {
        reason = "UNIT CAP REACHED";
        return false;
    }
    if (funds.materials.current < balance_rules().fuel.shipment_material_cost ||
        !production_manager_.deduct_faction_resources(player, balance_rules().fuel.shipment_material_cost, Amount::zero())) {
        reason = "INSUFFICIENT MATERIALS";
        return false;
    }
    const Port& port = *port_network_.port(port_id);
    const EntityId ship = launch_cargo_ship(player, port);
    if (ship == INVALID_ENTITY) {
        production_manager_.update_storage(production_manager_.faction_storage(player), balance_rules().fuel.shipment_material_cost, Amount::zero());
        reason = "UNIT CAP REACHED";
        return false;
    }
    const legacy::Single speed = transport::speed_at_least_one(
        legacy::Single::from_fixed(get_unit_prototypes().at(*cargo_ship_type(player)).speed));
    const Fixed berth_x = transport::single_rounded(port.berth_x), berth_y = transport::single_rounded(port.berth_y);
    const Fixed lane = motion::length(berth_x - transport::single_rounded(port.entry_x),
                                      berth_y - transport::single_rounded(port.entry_y));
    const uint32_t total = transport::estimate_ticks(legacy::Single::from_fixed(lane), speed);
    FuelShipment shipment{player, berth_x, berth_y, total, ship, total};
    shipment.port_id = port_id;
    fuel_.shipments.push_back(shipment);
    reason = "FUEL SHIPMENT INBOUND BY SEA";
    return true;
}

const FuelShipment* Simulation::fuel_shipment(FactionId faction) const {
    for (const auto& shipment : fuel_.shipments) {
        if (shipment.faction == faction) return &shipment;
    }
    return nullptr;
}

// Where a unit goes to work on a station or line: the station itself, or the
// nearest stretch of the line it can stand on.
bool Simulation::power_work_point(EntityId unit, PowerOrder order, uint32_t target, Fixed& x, Fixed& y) const {
    const auto* position = component_manager_.get_component<Position>(unit);
    if (!position) return false;
    const auto& navigation = navigation_for(unit);
    const auto reachable = [&](Fixed fx, Fixed fy) {
        return navigation.is_walkable(navigation.to_grid_x(fx), navigation.to_grid_y(fy)) &&
            (!theater_.water_rules || is_land_position(fx, fy));
    };
    if (order == PowerOrder::CAPTURE_STATION) {
        const PowerNode* node = power_grid_.node(target);
        if (!node) return false;
        if (reachable(node->x, node->y)) { x = node->x; y = node->y; return true; }
        // A station's own ground may be blocked; stop beside it.
        for (const Fixed ring : {Fixed::from_int(15), Fixed::from_int(30)}) {
            for (int step = 0; step < 8; ++step) {
                const motion::Angle bearing = motion::Angle::from_raw(static_cast<std::uint32_t>(step) << 29);
                const Fixed px = node->x + mow::sim::cos(bearing) * ring;
                const Fixed py = node->y + mow::sim::sin(bearing) * ring;
                if (reachable(px, py)) { x = px; y = py; return true; }
            }
        }
        return false;
    }
    // A repair is done at the break; other work anywhere along the line.
    const PowerLine* line = power_grid_.line(target);
    if (!line) return false;
    const bool at_break = order == PowerOrder::REPAIR_LINE;
    const Fixed from_x = at_break ? line->cut_x : position->x;
    const Fixed from_y = at_break ? line->cut_y : position->y;
    std::optional<Fixed> best;
    for (const auto& point : power_grid_.sample_line(target, Fixed::from_int(20))) {
        const Fixed distance = motion::length(point[0] - from_x, point[1] - from_y);
        if ((best && distance >= *best) || !reachable(point[0], point[1])) continue;
        best = distance;
        x = point[0];
        y = point[1];
    }
    return best.has_value();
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
                if (line->repair_ticks_left > 0) return "POWER LINE REPAIR UNDER WAY";
                if (!is_construction_unit(unit)) return "ENGINEER REQUIRED TO REPAIR POWER LINES";
                const auto* funds = production_manager_.tactical_resources(production_manager_.faction_storage(faction->faction_id));
                if (!funds || funds->materials.current < power_grid_.repair_cost(target)) return "INSUFFICIENT MATERIALS";
                break;
            }
            default:
                return "UNKNOWN POWER ORDER";
        }
    }
    Fixed x, y;
    if (!power_work_point(unit, order, target, x, y)) return "NO GROUND ROUTE TO IT";
    return {};
}

size_t Simulation::issue_power_command(EntityId unit, FactionId faction, PowerOrder order, uint32_t target) {
    if (!power_order_refusal(unit, order, target).empty()) return 0;
    return issue_commands({unit}, faction, CommandType::HARVEST, Fixed::zero(), Fixed::zero(), power_order_extra(order, target));
}

void Simulation::order_power_work(EntityId unit, uint32_t extra) {
    const auto order = static_cast<PowerOrder>((extra >> 16) & 0xFFu);
    const uint32_t target = extra & 0xFFFFu;
    Fixed x, y;
    if (!power_order_refusal(unit, order, target).empty() || !power_work_point(unit, order, target, x, y)) return;
    // One errand at a time: a new one replaces any capture the unit was on.
    std::erase_if(fuel_.captures, [unit](const FuelCapture& capture) { return capture.unit == unit; });
    std::erase_if(sites_.captures, [unit](const SiteCapture& capture) { return capture.unit == unit; });
    std::erase_if(power_work_.tasks, [unit](const PowerTask& task) { return task.unit == unit; });
    power_work_.tasks.push_back({unit, order, target, x, y});
    move_unit(unit, x, y);
}

void Simulation::update_power_grid() {
    if (!power_grid_.active()) return;
    std::erase_if(power_work_.tasks, [this](const PowerTask& task) {
        const auto* position = component_manager_.get_component<Position>(task.unit);
        const auto* faction = component_manager_.get_component<Faction>(task.unit);
        const auto* health = component_manager_.get_component<Health>(task.unit);
        if (!position || !faction || (health && health->is_dead)) return true;
        const int side = static_cast<int>(faction->faction_id);
        const PowerNode* station = task.order == PowerOrder::CAPTURE_STATION ? power_grid_.node(task.target) : nullptr;
        const Fixed px = position->x, py = position->y;
        const auto at = [px, py](Fixed x, Fixed y) { return motion::within(x - px, y - py, balance_rules().power.work_radius); };
        const auto at_line = [&] {
            const auto distance = power_grid_.distance_to_line(task.target, px, py);
            return distance && *distance <= balance_rules().power.work_radius;
        };
        const bool arrived = station
            ? at(station->x, station->y) || at(task.x, task.y)
            : task.order == PowerOrder::REPAIR_LINE ? at(task.x, task.y) : at_line();
        if (arrived) {
            switch (task.order) {
                case PowerOrder::CAPTURE_STATION: power_grid_.capture_station(task.target, side); break;
                case PowerOrder::CAPTURE_LINE: power_grid_.capture_line(task.target, side); break;
                case PowerOrder::SEVER_LINE: power_grid_.sever_line(task.target, px, py); break;
                case PowerOrder::REPAIR_LINE: {
                    const PowerLine* line = power_grid_.line(task.target);
                    if (!line || line->intact || line->repair_ticks_left > 0) break;
                    // Paid when the work starts, like any construction.
                    if (!production_manager_.deduct_faction_resources(faction->faction_id, power_grid_.repair_cost(task.target), Amount::zero())) {
                        power_work_.notices[static_cast<size_t>(side)] = "POWER LINE REPAIR REFUSED // INSUFFICIENT MATERIALS";
                        break;
                    }
                    power_grid_.begin_repair(task.target, side);
                    power_work_.notices[static_cast<size_t>(side)].clear();
                    break;
                }
            }
            return true;
        }
        // A unit sent elsewhere, or one that has stopped short, gives up.
        const auto target = orders_.move_targets.find(task.unit);
        return target == orders_.move_targets.end() ||
            !motion::within(task.x - target->second.arrival.x, task.y - target->second.arrival.y,
                            balance_rules().power.work_radius);
    });
    power_grid_.update();
    for (size_t side = 0; side < FACTION_COUNT; ++side) {
        const EntityId storage = production_manager_.faction_storage(static_cast<FactionId>(side));
        if (storage == INVALID_ENTITY) continue;
        const PowerSupply supply = power_grid_.supply(static_cast<int>(side));
        production_manager_.set_tactical_power(storage, supply.generation_mw, supply.demand_mw);
    }
}

const std::string& Simulation::fuel_supply_reason(FactionId faction) const {
    return fuel_.reasons[static_cast<size_t>(faction)];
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
        for (const auto& capture : fuel_.captures) {
            const auto* faction = component_manager_.get_component<Faction>(capture.unit);
            if (capture.depot != id || !faction) continue;
            status.capturing = true;
            status.capturing_faction = static_cast<int>(faction->faction_id);
        }
        depots.push_back(status);
    }
    std::sort(depots.begin(), depots.end(),   // total-order: one per node id
        [](const FuelDepotStatus& a, const FuelDepotStatus& b) { return a.id < b.id; });
    return depots;
}

bool Simulation::begin_control_point_battle(const std::vector<ControlPointDefinition>& points,
                                            FactionId player, FactionId enemy, uint32_t hold_duration_ticks) {
    return control_point_battle_.begin(points, player, enemy, hold_duration_ticks);
}

// The zone's centre is one of the owner's airfields, never the place passed in.
bool Simulation::configure_reinforcement_delivery(Fixed /*x*/, Fixed /*y*/, Fixed radius, FactionId owner) {
    Fixed field_x, field_y;
    const size_t airfield_count = territorial_control_.active_installation_count(owner, InstallationType::AIRFIELD);
    if (airfield_count == 0 || !territorial_control_.get_active_installation_position(owner, InstallationType::AIRFIELD, field_x, field_y)) {
        reinforcement_delivery_.reject("AIRFIELD REQUIRED FOR REINFORCEMENTS");
        return false;
    }
    if (!reinforcement_delivery_.configure(field_x, field_y, radius, owner)) return false;
    if (airfield_count == 1) return reinforcement_delivery_.select_airfield(field_x, field_y);
    reinforcement_delivery_.require_airfield_selection();
    return true;
}

bool Simulation::select_reinforcement_delivery_zone(FactionId player, Fixed x, Fixed y) {
    if (player != reinforcement_delivery_.owner()) return false;
    Fixed airfield_x, airfield_y;
    if (!territorial_control_.get_active_installation_position_near(player, InstallationType::AIRFIELD, x, y,
                                                                    balance_rules().reinforcement.airfield_pick_reach, airfield_x, airfield_y)) {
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
    return production_manager_.deduct_faction_resources(player, package.material_cost, Amount::zero());
}

void Simulation::set_reinforcement_resources(FactionId faction, Amount material, Amount energy) {
    const EntityId line = production_manager_.faction_line(faction);
    auto storage = production_manager_.storages().find(line);
    if (storage == production_manager_.storages().end()) return;
    storage->second.metal_storage = mow::sim::max(Amount::zero(), material);
    storage->second.energy_storage = mow::sim::max(Amount::zero(), energy);
    storage->second.tactical.materials.current = storage->second.metal_storage;
    storage->second.tactical.fuel.current = mow::sim::min(storage->second.energy_storage,
                                                          storage->second.tactical.fuel.capacity);
}

Fixed Simulation::get_unit_x(EntityId entity) const {
    auto* pos = component_manager_.get_component<Position>(entity);
    return pos ? pos->x : Fixed::zero();
}

Fixed Simulation::get_unit_y(EntityId entity) const {
    auto* pos = component_manager_.get_component<Position>(entity);
    return pos ? pos->y : Fixed::zero();
}

bool Simulation::has_move_target(EntityId entity) const {
    return orders_.move_targets.find(entity) != orders_.move_targets.end();
}

bool Simulation::is_making_room(EntityId entity) const {
    const auto* steering = component_manager_.get_component<GroundSteering>(entity);
    return steering && steering->yielding && orders_.move_targets.find(entity) != orders_.move_targets.end();
}

bool Simulation::get_unit_route(EntityId entity, std::vector<std::pair<Fixed, Fixed>>& out) const {
    out.clear();
    const auto target = orders_.move_targets.find(entity);
    const auto* position = component_manager_.get_component<Position>(entity);
    if (target == orders_.move_targets.end() || !position) return false;
    out.emplace_back(position->x, position->y);
    if (!trace_route_leg(entity, position->x, position->y, target->second, out)) return true;
    // Each queued leg starts where the previous one arrives.
    if (const auto queue = orders_.queued_moves.find(entity); queue != orders_.queued_moves.end()) {
        for (const auto& waypoint : queue->second) {
            const auto [from_x, from_y] = out.back();
            if (!trace_route_leg(entity, from_x, from_y, waypoint, out)) break;
        }
    }
    return true;
}

// Appends one leg's turns and arrival point after (from_x, from_y), which the
// caller has already placed in `route`. Returns false when the leg stopped
// short (the point cap or a dead end), so later legs cannot follow it.
bool Simulation::trace_route_leg(EntityId entity, Fixed from_x, Fixed from_y, const MoveTarget& target,
                                 std::vector<std::pair<Fixed, Fixed>>& route) const {
    const auto& navigation = navigation_for(entity);
    const Fixed arrival_x = target.arrival.x;
    const Fixed arrival_y = target.arrival.y;
    const Fixed route_x = target.strategic_route.x;
    const Fixed route_y = target.strategic_route.y;

    // Walk the same flow field update_movement steers by. The unit drives in
    // its cell's flow direction from wherever it stands in that cell, so step
    // whole cells from the unit's own position rather than snapping to cell
    // centres. A corner is a cell where that direction changes. Once the
    // arrival point is in line of sight the movement system drives straight
    // at it, so the walk ends there.
    constexpr int MAX_TRACE_CELLS = 4096;
    const Fixed cell = navigation.cell_extent();
    Fixed x = from_x;
    Fixed y = from_y;
    GridStep heading{0, 0};
    const auto sees_arrival = [&] {
        return navigation.has_line_of_sight(x, y, arrival_x, arrival_y);
    };
    bool reaches_arrival = sees_arrival();
    for (int step = 0; !reaches_arrival && step < MAX_TRACE_CELLS &&
            route.size() + 2 < MAX_ROUTE_POINTS; ++step) {
        const GridStep direction = navigation.flow_direction(x, y, route_x, route_y);
        if (direction.first == 0 && direction.second == 0) break;
        if (step > 0 && direction != heading) route.emplace_back(x, y);
        heading = direction;
        x += Fixed::from_int(direction.first) * cell;
        y += Fixed::from_int(direction.second) * cell;
        reaches_arrival = sees_arrival();
    }
    if (route.back() != std::pair<Fixed, Fixed>{x, y}) {
        // Where the walk ends is a turn unless the last leg already points
        // at the arrival point.
        const Fixed cross = Fixed::from_int(heading.first) * (arrival_y - y) -
                            Fixed::from_int(heading.second) * (arrival_x - x);
        if (!reaches_arrival || mow::sim::abs(cross) > mow::sim::mul_div(cell, 1, 100)) {
            route.emplace_back(x, y);
        }
    }
    if (reaches_arrival) route.emplace_back(arrival_x, arrival_y);
    return reaches_arrival && route.size() + 2 < MAX_ROUTE_POINTS;
}

bool Simulation::get_aircraft_approach_pose(EntityId entity, Fixed& altitude, mow::sim::Angle& pitch,
                                            mow::sim::Angle& bank) const {
    const auto it = orders_.ferry_flights.find(entity);
    if (it == orders_.ferry_flights.end() || !it->second.approach || it->second.leaving) return false;
    const auto& pose = it->second.approach->pose;
    altitude = pose.altitude;
    pitch = pose.pitch;
    bank = pose.bank;
    return true;
}

mow::sim::Angle Simulation::get_unit_heading(EntityId entity) const {
    if (const auto it = orders_.ferry_flights.find(entity); it != orders_.ferry_flights.end() && it->second.approach && !it->second.leaving)
        return it->second.approach->pose.heading;
    if (const auto* steering = component_manager_.get_component<GroundSteering>(entity)) {
        return steering->heading;
    }
    // Moving means faster than 0.1 mm a second on either axis: 7 of the 65536ths or more.
    constexpr Fixed kStill = Fixed::from_raw(6);
    if (const auto* velocity = component_manager_.get_component<Velocity>(entity);
        velocity && (mow::sim::abs(velocity->x) > kStill || mow::sim::abs(velocity->y) > kStill)) {
        return mow::sim::atan2(velocity->x, velocity->y);
    }
    return mow::sim::Angle::zero();
}

bool Simulation::get_unit_off_road_state(EntityId entity, Amount& wear, Fixed& distance,
                                          Fixed& speed_multiplier) const {
    const auto* off_road = component_manager_.get_component<OffRoadWear>(entity);
    if (!off_road) return false;
    // For the view. The penalty is the one movement applies.
    const auto& settings = get_off_road_settings();
    wear = off_road->accumulated;
    distance = off_road->distance_traveled;
    speed_multiplier = Fixed::one() - mow::sim::min(settings.maximum_speed_penalty,
        mow::sim::fixed_of(off_road->accumulated) * settings.speed_penalty_per_wear);
    return true;
}

bool Simulation::get_unit_steering_state(EntityId entity, mow::sim::Angle& heading, mow::sim::Angle& desired_heading,
                                         Fixed& speed) const {
    const auto* steering = component_manager_.get_component<GroundSteering>(entity);
    if (!steering) return false;
    heading = steering->heading;
    desired_heading = steering->desired_heading;
    speed = steering->current_speed;
    return true;
}

bool Simulation::get_unit_health(EntityId entity, Amount& current, Amount& max) const {
    const auto* health = component_manager_.get_component<Health>(entity);
    if (!health) return false;
    current = health->current;
    max = health->max;
    return true;
}

bool Simulation::may_see_orders(FactionId viewer, EntityId entity) const {
    const auto* faction = component_manager_.get_component<Faction>(entity);
    return faction && faction->faction_id == viewer;
}

int Simulation::intelligence_age_ticks(EntityId entity) {
    const Intelligence* record = logistics_manager_.get_intelligence(entity);
    return record ? static_cast<int>(tick_ - record->last_seen_tick) : -1;
}

bool Simulation::is_intelligence_stale(EntityId entity) {
    const Intelligence* record = logistics_manager_.get_intelligence(entity);
    return record && tick_ - record->last_seen_tick > STALE_INTELLIGENCE_TICKS;
}

bool Simulation::get_unit_is_dead(EntityId entity) {
    auto* health = component_manager_.get_component<Health>(entity);
    return health ? health->is_dead : true;
}

bool Simulation::apply_damage(EntityId entity, Amount damage) {
    auto* health = component_manager_.get_component<Health>(entity);
    if (!health) return false;
    health->current -= damage;
    health->is_dead = health->current <= Amount::zero();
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
    if (dead_health && (dead_health->is_dead || dead_health->current <= Amount::zero()))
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

// ===== Faction Initialization =====


void Simulation::configure_world_size(Fixed width, Fixed height) {
    if (width < Fixed::one() || height < Fixed::one()) return;
    theater_.width = width;
    theater_.height = height;

    command_position_scale_ = std::max(width, height) > Fixed::from_int(327) ? 1 : kFineCommandScale;

    terrain_.set_world_bounds(width, height);
    // Navigation stays at the 320 cell strategic resolution of the authored heightmap.
    const Pathfinding grid = Pathfinding::over_theater(width, height);
    grids_.ground = grid;
    grids_.naval = grid;
    grids_.air = grid;
}

void Simulation::configure_theater_landmasses(
    Fixed first_center_x, Fixed first_center_y, Fixed first_width, Fixed first_height,
    Fixed second_center_x, Fixed second_center_y, Fixed second_width, Fixed second_height) {
    // Twice the offset against the whole side, so that no half is ever rounded. On the edge is inside.
    auto inside = [](Fixed x, Fixed y, Fixed cx, Fixed cy, Fixed width, Fixed height) {
        const Fixed dx = mow::sim::abs(x - cx), dy = mow::sim::abs(y - cy);
        return dx + dx <= width && dy + dy <= height;
    };
    for (int y = 0; y < 320; ++y) {
        for (int x = 0; x < 320; ++x) {
            const Fixed world_x = grids_.ground.to_world_x(x);
            const Fixed world_y = grids_.ground.to_world_y(y);
            const bool land = inside(world_x, world_y, first_center_x, first_center_y, first_width, first_height) ||
                inside(world_x, world_y, second_center_x, second_center_y, second_width, second_height);
            grids_.ground.set_cell(x, y, land);
            grids_.naval.set_cell(x, y, !land);
        }
    }
    theater_.water_rules = true;
}

bool Simulation::is_land_position(Fixed x, Fixed y) const {
    if (!theater_.water_rules) return true;
    return grids_.ground.is_walkable(grids_.ground.to_grid_x(x), grids_.ground.to_grid_y(y));
}

void Simulation::block_civilian_area(Fixed x, Fixed y, Fixed radius) {
    if (!is_land_position(x, y) || radius < Fixed::zero()) return;
    grids_.ground.block_world_area(x, y, radius);
}

bool Simulation::site_claimed(Fixed x, Fixed y, Fixed half_x, Fixed half_y) const {
    // Levelling moves whole height cells, so keep one cell of clearance from
    // ground another structure already stands on.
    const Fixed margin = grids_.ground.cell_extent();
    for (const auto& claim : sites_.claims) {
        if (mow::sim::abs(claim.x - x) < claim.half_x + half_x + margin &&
            mow::sim::abs(claim.y - y) < claim.half_y + half_y + margin) {
            return true;
        }
    }
    return false;
}

bool Simulation::command_post_site_claimed(Fixed x, Fixed y, Fixed half_x, Fixed half_y) const {
    const Fixed two = Fixed::from_int(2);
    for (size_t index = 0; index < FACTION_COUNT; ++index) {
        const EntityId base = production_manager_.faction_line(static_cast<FactionId>(index));
        if (base == INVALID_ENTITY || !entity_manager_.is_alive(base)) continue;
        if (mow::sim::abs(get_unit_x(base) - x) < balance_rules().structures.observers.command_post_footprint_x / two + half_x &&
            mow::sim::abs(get_unit_y(base) - y) < balance_rules().structures.observers.command_post_footprint_y / two + half_y) {
            return true;
        }
    }
    return false;
}

StructureSite Simulation::assess_structure_site(uint8_t structure_type, Fixed x, Fixed y, bool check_command_post, bool check_site_claims) const {
    StructureSite site{};
    const StructureSiteRules rules = structure_site_rules(structure_type);
    if (rules.footprint_x <= Fixed::zero()) return site;

    const Fixed half_x = rules.footprint_x / Fixed::from_int(2);
    const Fixed half_y = rules.footprint_y / Fixed::from_int(2);
    if ((check_site_claims && site_claimed(x, y, half_x, half_y)) ||
        (check_command_post && command_post_site_claimed(x, y, half_x, half_y))) return site;
    const Fixed sample_x = rules.footprint_x / Fixed::from_int(4);
    const Fixed sample_y = rules.footprint_y / Fixed::from_int(4);
    const Fixed half_cell = grids_.ground.cell_extent() / Fixed::from_int(2);
    const Fixed west = grids_.ground.west_centre() - half_cell;
    const Fixed east = grids_.ground.east_centre() + half_cell;
    const Fixed north = grids_.ground.north_centre() - half_cell;
    const Fixed south = grids_.ground.south_centre() + half_cell;
    SiteHeights heights{};
    const auto at = [&heights](int row, int column) -> Fixed& { return heights[static_cast<size_t>(row * 5 + column)]; };
    Fixed total_height;
    for (int row = 0; row < 5; ++row) {
        for (int column = 0; column < 5; ++column) {
            const Fixed sample_world_x = x - half_x + sample_x * Fixed::from_int(column);
            const Fixed sample_world_y = y - half_y + sample_y * Fixed::from_int(row);
            if (sample_world_x < west || sample_world_x > east || sample_world_y < north || sample_world_y > south) return site;
            if (!is_land_position(sample_world_x, sample_world_y)) return site;
            at(row, column) = terrain_.height_at(sample_world_x, sample_world_y);
            total_height += at(row, column);
        }
    }

    Fixed minimum_height = at(0, 0);
    Fixed maximum_height = at(0, 0);
    Fixed rise_x, rise_y;   // the largest step between neighbouring samples each way
    for (int row = 0; row < 5; ++row) {
        for (int column = 0; column < 5; ++column) {
            minimum_height = mow::sim::min(minimum_height, at(row, column));
            maximum_height = mow::sim::max(maximum_height, at(row, column));
            if (column > 0) rise_x = mow::sim::max(rise_x, mow::sim::abs(at(row, column) - at(row, column - 1)));
            if (row > 0) rise_y = mow::sim::max(rise_y, mow::sim::abs(at(row, column) - at(row - 1, column)));
        }
    }
    // Whether a step is steeper than `slope`: the rise allowed over a sample spacing is exact.
    const auto steeper = [&](Amount slope) {
        return rise_x > mow::sim::mul_div(sample_x, slope.raw(), Amount::kOneRaw) ||
               rise_y > mow::sim::mul_div(sample_y, slope.raw(), Amount::kOneRaw);
    };
    const Fixed height_variation = maximum_height - minimum_height;
    site.pad_height = total_height / Fixed::from_int(25);
    if (!steeper(rules.direct_slope) && height_variation <= rules.direct_height_variation) {
        site.buildable = true;
        return site;
    }
    if (steeper(rules.earthworks_slope) || height_variation > rules.earthworks_height_variation) {
        return site;
    }
    Fixed total_depth;
    for (const Fixed height : heights) total_depth += mow::sim::abs(height - site.pad_height);
    // base + per metre * (total_depth / 25), rounded once. The variation limit above keeps the
    // product far inside 64 bits.
    const auto price = [&](Amount base, Amount per_meter) {
        const std::int64_t divisor = 25 * Fixed::kOneRaw;
        return base + Amount::from_raw((per_meter.raw() * total_depth.raw() + divisor / 2) / divisor);
    };
    site.buildable = true;
    site.earthworks = true;
    site.material = price(balance_rules().structures.earthworks.base_material, rules.earthworks_material_per_meter);
    site.fuel = price(balance_rules().structures.earthworks.base_fuel, rules.earthworks_fuel_per_meter);
    site.seconds = earthworks_seconds(heights);
    return site;
}

bool Simulation::validate_structure_placement(uint8_t structure_type, Fixed x, Fixed y) const {
    return assess_structure_site(structure_type, x, y).buildable;
}

bool Simulation::structure_site_claimed(uint8_t structure_type, Fixed x, Fixed y) const {
    const StructureSiteRules rules = structure_site_rules(structure_type);
    if (rules.footprint_x <= Fixed::zero()) return false;
    const Fixed half_x = rules.footprint_x / Fixed::from_int(2);
    const Fixed half_y = rules.footprint_y / Fixed::from_int(2);
    return site_claimed(x, y, half_x, half_y) || command_post_site_claimed(x, y, half_x, half_y);
}

bool Simulation::queue_structure(EntityId line, FactionId faction, uint8_t structure_type, Fixed x, Fixed y) {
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
    sites_.claims.push_back({x, y, rules.footprint_x / Fixed::from_int(2), rules.footprint_y / Fixed::from_int(2), site.pad_height});
    return true;
}

bool Simulation::validate_engineer_placement(Fixed x, Fixed y) const {
    if (!is_land_position(x, y) ||
        !grids_.ground.is_walkable(grids_.ground.to_grid_x(x), grids_.ground.to_grid_y(y))) {
        return false;
    }

    // A construction unit needs one usable local building footprint. Requiring
    // valid road probes in both axes rejected otherwise healthy slopes and
    // made engineer spawning much stricter than normal play.
    const StructureSite site = assess_structure_site(0, x, y, false, false);
    return site.buildable && !site.earthworks;
}

namespace {
// How many equal steps cover `length` so that none is longer than half a cell.
std::int64_t half_cell_steps(Fixed length, Fixed cell) {
    return (2 * length.raw() + cell.raw() - 1) / cell.raw();
}
}  // namespace

bool Simulation::validate_road_placement(Fixed start_x, Fixed start_y, Fixed end_x, Fixed end_y) const {
    const Fixed length = motion::length(end_x - start_x, end_y - start_y);
    if (length < grids_.ground.cell_extent() || length > balance_rules().orders.maximum_road_length) return false;

    const std::int64_t samples = std::max<std::int64_t>(2, half_cell_steps(length, grids_.ground.cell_extent()));
    Fixed previous_height = terrain_.height_at(start_x, start_y);
    for (std::int64_t index = 0; index <= samples; ++index) {
        const Fixed x = motion::along(start_x, end_x, index, samples);
        const Fixed y = motion::along(start_y, end_y, index, samples);
        if (!is_land_position(x, y) ||
            !grids_.ground.is_walkable(grids_.ground.to_grid_x(x), grids_.ground.to_grid_y(y))) return false;
        const Fixed height = terrain_.height_at(x, y);
        // No step may rise or fall more than it runs: rise > length / samples, without dividing.
        if (index > 0 && mow::sim::mul_div(mow::sim::abs(height - previous_height), samples, 1) > length) return false;
        previous_height = height;
    }
    return true;
}

bool Simulation::add_public_road(Fixed start_x, Fixed start_y, Fixed end_x, Fixed end_y) {
    const Fixed length = motion::length(end_x - start_x, end_y - start_y);
    if (length < Fixed::from_int(50) || length > Fixed::from_int(20000)) return false;
    const std::int64_t count = std::max<std::int64_t>(1, half_cell_steps(length, grids_.ground.cell_extent()));
    for (std::int64_t sample = 0; sample <= count; ++sample) {
        if (!is_land_position(motion::along(start_x, end_x, sample, count), motion::along(start_y, end_y, sample, count))) return false;
    }
    if (!road_network_.add_completed(start_x, start_y, end_x, end_y, get_road_settings().width)) return false;
    apply_completed_road(road_network_.segments().back());
    return true;
}

bool Simulation::queue_road(EntityId engineer, FactionId owner, Fixed start_x, Fixed start_y,
                            Fixed end_x, Fixed end_y) {
    if (!entity_manager_.is_alive(engineer) ||
        component_manager_.get_component<GroundSteering>(engineer) == nullptr) return false;
    const auto* faction = component_manager_.get_component<Faction>(engineer);
    if (!faction || faction->faction_id != owner || !validate_road_placement(start_x, start_y, end_x, end_y)) return false;

    if (!production_manager_.deduct_faction_resources(owner, get_road_settings().material_cost, Amount::zero())) return false;
    return road_network_.queue(engineer, owner, start_x, start_y, end_x, end_y,
                               road_build_seconds(motion::length(end_x - start_x, end_y - start_y)));
}

void Simulation::evict_ground_units(Fixed x, Fixed y, Fixed half_x, Fixed half_y) {
    // block_world_rectangle also takes half a cell beyond the footprint.
    const Fixed cell = grids_.ground.cell_extent();
    const Fixed reach_x = half_x + cell;
    const Fixed reach_y = half_y + cell;
    const auto entities = component_manager_.entities_with<Position, GroundSteering>(entity_manager_.get_entities());
    for (const auto entity : entities) {
        if (component_manager_.get_component<Aircraft>(entity) || component_manager_.get_component<NavalVessel>(entity)) continue;
        auto* position = component_manager_.get_component<Position>(entity);
        if (!position) continue;
        const Fixed at_x = position->x, at_y = position->y;
        if (mow::sim::abs(at_x - x) > reach_x || mow::sim::abs(at_y - y) > reach_y) continue;
        if (grids_.ground.is_walkable(grids_.ground.to_grid_x(position->x),
                                     grids_.ground.to_grid_y(position->y))) continue;
        // Try the closest side first, then the others, stepping a little further
        // out each ring in case the edge itself is water or another building.
        struct Way { Fixed distance, exit_x, exit_y; int side_x, side_y; };
        Way ways[4] = {
            {x + reach_x - at_x, x + reach_x + cell, at_y, 1, 0},
            {at_x - (x - reach_x), x - reach_x - cell, at_y, -1, 0},
            {y + reach_y - at_y, at_x, y + reach_y + cell, 0, 1},
            {at_y - (y - reach_y), at_x, y - reach_y - cell, 0, -1},
        };
        // Stable: of two sides equally near, the one listed first.
        std::stable_sort(std::begin(ways), std::end(ways), [](const Way& a, const Way& b) { return a.distance < b.distance; });
        bool moved = false;
        for (int ring = 0; ring < 8 && !moved; ++ring) {
            for (const auto& way : ways) {
                const Fixed push = cell * Fixed::from_int(ring);
                // The axis along the side is left exactly as it was.
                const Fixed out_x = way.side_x == 0 ? position->x
                    : way.side_x > 0 ? way.exit_x + push : way.exit_x - push;
                const Fixed out_y = way.side_y == 0 ? position->y
                    : way.side_y > 0 ? way.exit_y + push : way.exit_y - push;
                if (!grids_.ground.is_walkable(grids_.ground.to_grid_x(out_x),
                                              grids_.ground.to_grid_y(out_y))) continue;
                position->x = out_x;
                position->y = out_y;
                spatial_grid_.update(entity, out_x, out_y);
                if (auto* steering = component_manager_.get_component<GroundSteering>(entity)) steering->current_speed = Fixed::zero();
                moved = true;
                break;
            }
        }
    }
}

void Simulation::apply_completed_road(const RoadSegment& segment) {
    const Fixed cell = grids_.ground.cell_extent();
    const Fixed length = motion::length(segment.end_x - segment.start_x, segment.end_y - segment.start_y);
    const std::int64_t samples = std::max<std::int64_t>(2, half_cell_steps(length, cell));
    // The cells a road's width reaches either side, rounded up.
    const int cell_radius = static_cast<int>(std::max<std::int64_t>(0, (segment.width.raw() + cell.raw() - 1) / cell.raw()));
    for (std::int64_t index = 0; index <= samples; ++index) {
        const int center_x = grids_.ground.to_grid_x(motion::along(segment.start_x, segment.end_x, index, samples));
        const int center_y = grids_.ground.to_grid_y(motion::along(segment.start_y, segment.end_y, index, samples));
        for (int row = center_y - cell_radius; row <= center_y + cell_radius; ++row) {
            for (int column = center_x - cell_radius; column <= center_x + cell_radius; ++column) {
                if (grids_.ground.is_walkable(column, row)) {
                    grids_.ground.set_traversal_cost(column, row, get_road_settings().traversal_cost);
                }
            }
        }
    }
}

EntityId Simulation::create_faction_base(FactionId faction, Fixed x, Fixed y) {
    const auto data = get_faction_start_data().find(faction);
    if (data == get_faction_start_data().end() ||
        !grids_.ground.is_walkable(grids_.ground.to_grid_x(x), grids_.ground.to_grid_y(y)) ||
        production_manager_.faction_line(faction) != INVALID_ENTITY) return INVALID_ENTITY;
    const auto id = create_unit(x, y).id;
    set_unit_faction(id, faction);
    component_manager_.remove_component<Weapon>(id);
    const EconomyRules& economy = balance_rules().economy;
    component_manager_.add_component(id, UnitData{economy.command_post_speed, economy.command_post_sight});
    component_manager_.add_component(id, Health{economy.command_post_health, economy.command_post_health});
    const auto& start = data->second;
    production_manager_.add_storage(id, Storage{x, y, start.start_material, start.start_energy,
        economy.storage_capacity, economy.storage_capacity});
    ProductionLine line{}; line.storage_id = id; line.max_jobs = economy.production_queue_jobs;
    production_manager_.add_production_line(id, line);
    production_manager_.add_faction_production_line(faction, id);
    // Starting commanders do not generate resources. Economy comes from
    // territory sites claimed with harvest/extraction commands.
    return id;
}

void Simulation::initialize_faction(FactionId faction_id, Fixed x, Fixed y) {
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
    storage.metal_capacity = balance_rules().economy.storage_capacity;
    storage.energy_capacity = balance_rules().economy.storage_capacity;
    
    production_manager_.add_storage(static_cast<EntityId>(storage_id), storage);
    
    // Create production line for the faction
    int line_id = static_cast<int>(faction_id) * 10000 + 1;
    rts::ProductionLine line{};
    line.storage_id = static_cast<EntityId>(storage_id);
    line.build_speed_metal = Amount::one();
    line.build_speed_energy = Amount::one();
    line.active_jobs = 0;
    line.max_jobs = balance_rules().economy.production_queue_jobs;
    
    production_manager_.add_production_line(static_cast<EntityId>(line_id), line);
    production_manager_.add_faction_production_line(faction_id, static_cast<EntityId>(line_id));
    
    
    // Spawn starting units
    for (size_t i = 0; i < start_data.start_units.size(); ++i) {
        const Fixed offset_x = Fixed::from_int(static_cast<std::int64_t>((i * 7) % 20) - 10);
        const Fixed offset_y = Fixed::from_int(static_cast<std::int64_t>((i * 11) % 20) - 10);
        create_unit_with_type(x + offset_x, y + offset_y, start_data.start_units[i], faction_id);
    }
}

int rts::Simulation::create_unit_with_type(Fixed x, Fixed y, rts::UnitType unit_type, rts::FactionId faction_id) {
    if (at_unit_cap(faction_id)) {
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
    const auto& navigation = proto.is_naval ? grids_.naval : grids_.ground;
    // The edges of the theatre, a cell beyond the outermost cell centres.
    const Fixed cell = navigation.cell_extent();
    const bool inside_theater = x >= navigation.west_centre() - cell && x <= navigation.east_centre() + cell &&
        y >= navigation.north_centre() - cell && y <= navigation.south_centre() + cell;
    // Runway aircraft are ferried into the theater from an external airfield;
    // their initial off-map position is intentionally outside the land/naval
    // spawn masks and must not be treated as a water spawn.
    if (theater_.water_rules && inside_theater && !proto.is_aircraft &&
        !navigation.is_walkable(navigation.to_grid_x(x), navigation.to_grid_y(y))) return -1;

    Entity entity = entity_manager_.create_entity();
    if (static_cast<size_t>(faction_id) < FACTION_COUNT) ++roster_.counts[static_cast<size_t>(faction_id)];
    
    Position pos = {x, y, terrain_.height_at(x, y)};
    // Newly spawned units must remain at their authored spawn point until an
    // authoritative command or autonomous system assigns a destination.
    Velocity vel{};
    Health hp = {proto.hp, proto.hp};
    
    Material mat = {balance_rules().economy.unit_supply_start, balance_rules().economy.unit_supply_capacity, Amount::zero()};
    
    Faction faction = {faction_id};
    
    const auto& weapon = proto.weapon;
    // The first shot waits a per-unit share of the reload (combat/legacy_timing.hpp).
    Weapon wep = {weapon.damage, weapon.range, combat::reload_ticks(weapon.reload_seconds),
                  weapon.projectile_speed, weapon.lead_bias, weapon.aoe_radius,
                  combat::first_shot_ticks(weapon.reload_seconds, entity.id),
                  weapon.hits_ground, weapon.hits_air, weapon.max_target_altitude};
    
    component_manager_.add_component(entity.id, pos);
    component_manager_.add_component(entity.id, vel);
    component_manager_.add_component(entity.id, hp);
    component_manager_.add_component(entity.id, mat);
    component_manager_.add_component(entity.id, faction);
    component_manager_.add_component(entity.id, wep);
    component_manager_.add_component(entity.id, UnitData{proto.speed, proto.view_range, static_cast<int>(unit_type), proto.intel_range, proto.flight_altitude});
    if (!proto.is_aircraft && !proto.is_naval) {
        GroundSteering steering{};
        steering.acceleration = proto.steering_acceleration;
        steering.deceleration = proto.steering_deceleration;
        steering.turn_rate = proto.steering_turn_rate;
        steering.turn_rate_at_speed = proto.steering_turn_rate_at_speed;
        steering.minimum_turn_radius = proto.steering_minimum_turn_radius;
        steering.max_reverse_speed = proto.steering_max_reverse_speed;
        steering.reverse_preference_threshold = proto.steering_reverse_preference_threshold;
        steering.reverse_preference_angle = proto.steering_reverse_preference_angle;
        steering.steering_response = proto.steering_response;
        steering.maneuver_turn_rate = proto.steering_maneuver_turn_rate;
        steering.can_pivot_turn = proto.steering_can_pivot_turn;
        steering.footprint_radius = proto.footprint_radius;
        component_manager_.add_component(entity.id, steering);
        component_manager_.add_component(entity.id, OffRoadWear{Amount::zero(), Fixed::zero(), unit_type});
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
        const Amount bunker = proto.operational_energy;
        component_manager_.add_component(entity.id, NavalVessel{x, y, bunker, bunker, proto.energy_consumption_rate, false});
    }
    if (proto.is_aircraft) {
        Aircraft aircraft{};
        aircraft.x = x;
        aircraft.y = y;
        aircraft.fuel = aircraft.max_fuel = proto.operational_energy;
        aircraft.fuel_consumption_rate = proto.energy_consumption_rate;
        aircraft.material = aircraft.max_material = proto.operational_material;
        aircraft.material_consumption_rate = proto.material_consumption_rate;
        aircraft.ammunition = aircraft.max_ammunition = proto.payload;
        aircraft.cruise_speed = proto.speed;
        aircraft.airborne_ticks = 0;
        aircraft.max_airborne_ticks = proto.max_airborne_ticks;
        aircraft.range = proto.operational_range;
        aircraft.status = Aircraft::Status::ON_GROUND;
        aircraft.mission = Aircraft::Mission::REFUEL;
        aircraft.type = proto.requires_runway
            ? Aircraft::Type::CONVENTIONAL
            : Aircraft::Type::VTOL;
        aircraft.target_base = INVALID_ENTITY;
        aircraft.closest_recovery_facility = INVALID_ENTITY;
        aircraft.predicted_return_energy = Amount::max();
        aircraft.predicted_return_material = Amount::max();
        aircraft.predicted_return_time_ms.reset();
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
            move_units_formation(formation, command_metres(cmd.target_x), command_metres(cmd.target_y),
                                 command_metres(cmd.extra & ~MOVE_QUEUE_FLAG),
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
    const Fixed x = mow::sim::clamp(command_metres(cmd.target_x), grids_.ground.west_centre(), grids_.ground.east_centre());
    const Fixed y = mow::sim::clamp(command_metres(cmd.target_y), grids_.ground.north_centre(), grids_.ground.south_centre());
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
            const Fixed target_x = command_metres(cmd.target_x);
            const Fixed target_y = command_metres(cmd.target_y);

            if ((cmd.extra & MOVE_QUEUE_FLAG) != 0) {
                queue_unit_move_with_route(static_cast<EntityId>(cmd.entity_id), target_x, target_y, target_x, target_y);
            } else if (cmd.extra != 0) {
                // The route point is the target moved over by the spacing.
                const Fixed spacing = command_metres(cmd.extra);
                const Fixed route_x = target_x + spacing;
                const Fixed route_y = target_y + spacing;
                move_unit_with_route(static_cast<EntityId>(cmd.entity_id), target_x, target_y, route_x, route_y);
            } else {
                move_unit(static_cast<EntityId>(cmd.entity_id), target_x, target_y);
            }
            break;
        }
        case static_cast<uint8_t>(CommandType::ATTACK): {
            attack_unit(static_cast<EntityId>(cmd.entity_id), static_cast<EntityId>(cmd.extra));
            break;
        }
        case static_cast<uint8_t>(CommandType::STOP): {
            stop_unit(cmd.entity_id);
            break;
        }
        case static_cast<uint8_t>(CommandType::BUILD): {
            const Fixed build_x = command_metres(cmd.target_x);
            const Fixed build_y = command_metres(cmd.target_y);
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
            const InstallationType installation_type = static_cast<InstallationType>(cmd.extra);
            install_fob(static_cast<EntityId>(cmd.entity_id), command_metres(cmd.target_x), command_metres(cmd.target_y),
                        installation_type);
            break;
        }
        case static_cast<uint8_t>(CommandType::REQUISITION): {
            const UnitType unit_type = static_cast<UnitType>(cmd.extra);
            requisition_unit(static_cast<EntityId>(cmd.entity_id), command_metres(cmd.target_x), command_metres(cmd.target_y),
                             unit_type);
            break;
        }
        case static_cast<uint8_t>(CommandType::ENGINEER_BUILD): {
            order_engineer_build(static_cast<EntityId>(cmd.entity_id), static_cast<uint16_t>(cmd.extra & 0xFFFFu),
                                 command_metres(cmd.target_x), command_metres(cmd.target_y),
                                 (cmd.extra & ENGINEER_BUILD_QUEUE_FLAG) != 0);
            break;
        }
        case static_cast<uint8_t>(CommandType::QUEUE_UNIT): {
            if (const auto* owner = component_manager_.get_component<Faction>(cmd.entity_id)) {
                order_unit(owner->faction_id, static_cast<UnitType>(cmd.extra),
                           command_metres(cmd.target_x), command_metres(cmd.target_y));
            }
            break;
        }
        case static_cast<uint8_t>(CommandType::QUEUE_ROAD): {
            if (const auto* owner = component_manager_.get_component<Faction>(cmd.entity_id)) {
                queue_road(static_cast<EntityId>(cmd.entity_id), owner->faction_id,
                           command_metres(cmd.target_x), command_metres(cmd.target_y),
                           command_metres(static_cast<int16_t>(cmd.extra >> 16)),
                           command_metres(static_cast<int16_t>(cmd.extra & 0xFFFFu)));
            }
            break;
        }
        case static_cast<uint8_t>(CommandType::DESTROY_SITE): {
            destroy_resource_site(static_cast<EntityId>(cmd.entity_id), command_metres(cmd.target_x),
                                  command_metres(cmd.target_y));
            break;
        }
        case static_cast<uint8_t>(CommandType::SELECT_REINFORCEMENT_ZONE): {
            if (const auto* owner = component_manager_.get_component<Faction>(cmd.entity_id)) {
                select_reinforcement_delivery_zone(owner->faction_id, command_metres(cmd.target_x),
                                                   command_metres(cmd.target_y));
            }
            break;
        }
        case static_cast<uint8_t>(CommandType::REQUEST_REINFORCEMENT): {
            if (const auto* owner = component_manager_.get_component<Faction>(cmd.entity_id)) request_reinforcement_delivery(owner->faction_id);
            break;
        }
        case static_cast<uint8_t>(CommandType::HARVEST): {
            if ((cmd.extra & POWER_ORDER_FLAG) != 0) order_power_work(static_cast<EntityId>(cmd.entity_id), cmd.extra);
            else harvest_resource(static_cast<EntityId>(cmd.entity_id), command_metres(cmd.target_x), command_metres(cmd.target_y));
            break;
        }
        case static_cast<uint8_t>(CommandType::RETURN): {
            return_unit(static_cast<EntityId>(cmd.entity_id));
            break;
        }
        case static_cast<uint8_t>(CommandType::DEFEND): {
            defend_area(static_cast<EntityId>(cmd.entity_id), command_metres(cmd.target_x), command_metres(cmd.target_y));
            break;
        }
        case static_cast<uint8_t>(CommandType::PATROL): {
            patrol_unit(static_cast<EntityId>(cmd.entity_id), command_metres(cmd.target_x), command_metres(cmd.target_y));
            break;
        }
        default:
            break;
    }
}


} // namespace rts
