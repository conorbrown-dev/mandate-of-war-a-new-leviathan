// Read-only questions a host asks of the world.
#include "simulation/simulation.hpp"
#include <algorithm>
#include "data/balance_rules.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/off_road.hpp"
#include "mow/sim/trig.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/number_types.hpp"

namespace rts {

SimulationState Simulation::get_state() const {
    SimulationState state;
    state.tick_number = world_.run.tick;
    
    const auto& entities = world_.entities.get_entities();
    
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
        auto* pos = world_.components.get_component<Position>(eid);
        auto* vel = world_.components.get_component<Velocity>(eid);
        auto* hp = world_.components.get_component<Health>(eid);
        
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

std::vector<std::pair<Fixed, Fixed>> Simulation::get_unit_waypoints(EntityId entity) const {
    std::vector<std::pair<Fixed, Fixed>> waypoints;
    const auto* target = world_.components.get_component<MoveTarget>(entity);
    if (!target) return waypoints;
    waypoints.emplace_back(target->arrival.x, target->arrival.y);
    if (const auto* queue = world_.components.get_component<MoveQueue>(entity)) {
        for (const auto& waypoint : queue->legs) waypoints.emplace_back(waypoint.arrival.x, waypoint.arrival.y);
    }
    return waypoints;
}

std::size_t Simulation::queued_waypoint_count(EntityId entity) const {
    const auto* queue = world_.components.get_component<MoveQueue>(entity);
    return queue ? queue->legs.size() : 0;
}

std::vector<EntityId> Simulation::get_entity_list() const {
    auto entities = world_.entities.get_entities();
    std::erase_if(entities, [this](EntityId entity) { return world_.components.get_component<PortFacility>(entity) != nullptr; });
    return entities;
}

bool Simulation::structure_queued(FactionId faction, uint8_t structure_type) const {
    const auto line = world_.production.production_lines.find(construction::faction_line(world_.production, faction));
    if (line == world_.production.production_lines.end()) return false;
    auto queue = line->second.queue;
    for (; !queue.empty(); queue.pop()) {
        const auto& job = queue.front();
        if (job.type != ConstructionQueueEntry::Type::BUILDING) continue;
        if (job.structure_type == structure_type ||
            (job.structure_type == EARTHWORKS_JOB && job.graded_structure == structure_type)) return true;
    }
    return false;
}

int Simulation::recon_flights_in_air(FactionId faction) const {
    int flights = 0;
    for (const EntityId plane : world_.components.view<ReconFlight>()) {
        const auto* owner = world_.components.get_component<Faction>(plane);
        if (owner && owner->faction_id == faction) ++flights;
    }
    return flights;
}

const std::string& Simulation::fuel_supply_reason(FactionId faction) const {
    return world_.fuel.reasons[static_cast<size_t>(faction)];
}

Fixed Simulation::get_unit_x(EntityId entity) const {
    auto* pos = world_.components.get_component<Position>(entity);
    return pos ? pos->x : Fixed::zero();
}

Fixed Simulation::get_unit_y(EntityId entity) const {
    auto* pos = world_.components.get_component<Position>(entity);
    return pos ? pos->y : Fixed::zero();
}

bool Simulation::has_move_target(EntityId entity) const {
    return world_.components.get_component<MoveTarget>(entity) != nullptr;
}

bool Simulation::is_making_room(EntityId entity) const {
    const auto* steering = world_.components.get_component<GroundSteering>(entity);
    return steering && steering->yielding && world_.components.get_component<MoveTarget>(entity);
}

bool Simulation::get_unit_route(EntityId entity, std::vector<std::pair<Fixed, Fixed>>& out) const {
    out.clear();
    const auto* target = world_.components.get_component<MoveTarget>(entity);
    const auto* position = world_.components.get_component<Position>(entity);
    if (!target || !position) return false;
    out.emplace_back(position->x, position->y);
    if (!trace_route_leg(entity, position->x, position->y, *target, out)) return true;
    // Each queued leg starts where the previous one arrives.
    if (const auto* queue = world_.components.get_component<MoveQueue>(entity)) {
        for (const auto& waypoint : queue->legs) {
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

    // Walk the same flow field movement_system steers by. The unit drives in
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
    const auto* ferry = world_.components.get_component<FerryFlight>(entity);
    if (!ferry || !ferry->approach || ferry->leaving) return false;
    const auto& pose = ferry->approach->pose;
    altitude = pose.altitude;
    pitch = pose.pitch;
    bank = pose.bank;
    return true;
}

bool Simulation::get_unit_off_road_state(EntityId entity, Amount& wear, Fixed& distance,
                                          Fixed& speed_multiplier) const {
    const auto* off_road = world_.components.get_component<OffRoadWear>(entity);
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
    const auto* steering = world_.components.get_component<GroundSteering>(entity);
    if (!steering) return false;
    heading = steering->heading;
    desired_heading = steering->desired_heading;
    speed = steering->current_speed;
    return true;
}

bool Simulation::get_unit_health(EntityId entity, Amount& current, Amount& max) const {
    const auto* health = world_.components.get_component<Health>(entity);
    if (!health) return false;
    current = health->current;
    max = health->max;
    return true;
}

bool Simulation::may_see_orders(FactionId viewer, EntityId entity) const {
    const auto* faction = world_.components.get_component<Faction>(entity);
    return faction && faction->faction_id == viewer;
}

std::vector<Intelligence> Simulation::intelligence_records(FactionId viewer) const {
    std::vector<Intelligence> records = air::intelligence_snapshot(world_.components, world_.logistics);
    std::erase_if(records, [viewer](const Intelligence& record) { return record.observer != viewer; });
    return records;
}

int Simulation::intelligence_age_ticks(FactionId viewer, EntityId entity) const {
    const Intelligence* record = air::find_intelligence(world_.components, world_.logistics, entity);
    return record && record->observer == viewer ? static_cast<int>(world_.run.tick - record->last_seen_tick) : -1;
}

bool Simulation::is_intelligence_stale(FactionId viewer, EntityId entity) const {
    const Intelligence* record = air::find_intelligence(world_.components, world_.logistics, entity);
    return record && record->observer == viewer && world_.run.tick - record->last_seen_tick > STALE_INTELLIGENCE_TICKS;
}

bool Simulation::get_unit_is_dead(EntityId entity) const {
    auto* health = world_.components.get_component<Health>(entity);
    return health ? health->is_dead : true;
}

bool Simulation::get_unit_faction_id(EntityId entity, FactionId& faction_id) const {
    auto* faction = world_.components.get_component<Faction>(entity);
    if (!faction) return false;
    faction_id = faction->faction_id;
    return true;
}

bool Simulation::validate_structure_placement(uint8_t structure_type, Fixed x, Fixed y) const {
    return assess_structure_site(structure_type, x, y).buildable;
}

}  // namespace rts
