#include "movement/movement_system.hpp"

#include <algorithm>
#include <array>

#include "data/balance_rules.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/carrier.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/naval_vessel.hpp"
#include "ecs/components/off_road.hpp"
#include "ecs/components/resources.hpp"
#include "logistics/flight_orders.hpp"
#include "mow/sim/trig.hpp"
#include "movement/contact_grid_system.hpp"
#include "simulation/legacy_float.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/movement_tuning.hpp"
#include "simulation/number_types.hpp"
#include "simulation/off_road.hpp"

namespace rts::movement {

void movement_system(const MovementSystemWorld& w) {
    const auto entities = w.orders.components.entities_with<Position, Velocity>(w.entities.get_entities());
    // Each side's fuel store and each ground unit type's burn, looked up once a tick.
    std::array<Storage*, kSideCount> fuel_stores{};
    std::array<Amount, 256> burn_per_meter{};
    if (w.fuel.ground_burn) {
        w.fuel.starved.fill(0);
        for (size_t index = 0; index < kSideCount; ++index) {
            const auto store = w.production.storages().find(w.production.faction_storage(static_cast<FactionId>(index)));
            if (store != w.production.storages().end()) fuel_stores[index] = &store->second;
        }
        for (const auto& [type, prototype] : get_unit_prototypes()) {
            if (!prototype.is_aircraft && !prototype.is_naval)
                burn_per_meter[static_cast<uint8_t>(type)] = Amount::from_ratio(prototype.fuel_per_km.raw(), 1000 * Amount::kOneRaw);
        }
    }

    for (auto entity_id : entities) {
        auto* pos = w.orders.components.get_component<Position>(entity_id);
        auto* vel = w.orders.components.get_component<Velocity>(entity_id);
        if (!pos || !vel) {
            continue;
        }

        auto* aircraft = w.orders.components.get_component<Aircraft>(entity_id);
        auto* vessel = w.orders.components.get_component<NavalVessel>(entity_id);
        if ((aircraft && aircraft->status != Aircraft::Status::AIRBORNE) || (vessel && vessel->is_stranded)) {
            *vel = Velocity{};
            continue;
        }

        // Runway approaches own movement through rollout; generic point
        // steering must not move the plane a second time or stop it in mid-air.
        if (const auto ferry = w.orders.orders.ferry_flights.find(entity_id); ferry != w.orders.orders.ferry_flights.end() &&
            !ferry->second.leaving && !ferry->second.landed) continue;

        auto& navigation = navigation_for(w.orders.components, w.orders.grids, entity_id);
        bool road_marching = false;
        const Fixed heading_x = vel->x;
        const Fixed heading_y = vel->y;
        auto target = w.orders.orders.move_targets.find(entity_id);
        if (target != w.orders.orders.move_targets.end()) {
            const Fixed dx = target->second.arrival.x - pos->x;
            const Fixed dy = target->second.arrival.y - pos->y;
            const Fixed distance = motion::length(dx, dy);
            const auto* data = w.orders.components.get_component<UnitData>(entity_id);
            const Fixed base_move_speed = data ? data->speed : Fixed::from_int(12);
            const Fixed road_multiplier = vessel || aircraft
                ? Fixed::one() : navigation.movement_speed_multiplier(pos->x, pos->y);
            const auto* off_road = w.orders.components.get_component<OffRoadWear>(entity_id);
            const Fixed wear_speed_penalty = off_road
                ? mow::sim::min(get_off_road_settings().maximum_speed_penalty,
                    mow::sim::fixed_of(off_road->accumulated) * get_off_road_settings().speed_penalty_per_wear)
                : Fixed::zero();
            const auto* unit_faction = w.orders.components.get_component<Faction>(entity_id);
            road_marching = !vessel && !aircraft && unit_faction &&
                distance > tuning().road_march_minimum_distance &&
                !near_enemy(w.contacts, pos->x, pos->y, unit_faction->faction_id);
            const Fixed move_speed = base_move_speed * road_multiplier * (Fixed::one() - wear_speed_penalty) *
                (road_marching ? tuning().road_march_speed_multiplier : Fixed::one());
            const Fixed max_step = motion::per_tick(move_speed);

            const auto steer_toward = [&](Fixed desired_x, Fixed desired_y) {
                if (auto* steering = w.orders.components.get_component<GroundSteering>(entity_id)) {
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
                        ? zero : maximum_speed * tuning().turn_crawl_speed_share;
                    // Begin braking before the arrival radius. This keeps the
                    // kinematic vehicle from teleporting onto its final slot.
                    const Fixed stopping_speed = mow::sim::sqrt(mow::sim::max(
                        zero,
                        Fixed::from_int(2) * steering->deceleration *
                            mow::sim::max(distance - tuning().arrival_radius, zero)));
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
                                                     mow::sim::max(fitting_speed, tuning().minimum_turning_speed));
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
                ? mow::sim::max(tuning().arrival_radius, max_step)
                : tuning().arrival_radius;
            if (distance <= arrival_radius) {
                complete_move(w.orders, entity_id);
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

        if (aircraft && w.orders.orders.move_targets.find(entity_id) == w.orders.orders.move_targets.end() && air::orbit_eligible(w.orders.components, w.orders.orders, entity_id)) {
            const auto* data = w.orders.components.get_component<UnitData>(entity_id);
            const Fixed speed = mow::sim::max(data ? data->speed : aircraft->cruise_speed, Fixed::one());
            auto orbit = w.orders.orders.air_orbits.find(entity_id);
            if (orbit == w.orders.orders.air_orbits.end()) {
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
                orbit = w.orders.orders.air_orbits.emplace(entity_id, created).first;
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
        if (w.fuel.ground_burn && !aircraft && !vessel) {
            const Fixed driven = motion::length(pos->x - previous_x, pos->y - previous_y);
            const auto* data = w.orders.components.get_component<UnitData>(entity_id);
            const auto* owner = w.orders.components.get_component<Faction>(entity_id);
            const size_t side = owner ? static_cast<size_t>(owner->faction_id) : kSideCount;
            // Command posts and mod units have no unit type (-1) and burn nothing.
            const bool typed = data && data->unit_type >= 0 && static_cast<size_t>(data->unit_type) < burn_per_meter.size();
            const Amount need = typed ? mow::sim::times(burn_per_meter[static_cast<size_t>(data->unit_type)], driven) : Amount::zero();
            if (need > Amount::zero() && side < kSideCount && fuel_stores[side]) {
                auto& fuel = fuel_stores[side]->tactical.fuel;
                if (fuel.current >= need) {
                    fuel.current -= need;
                    fuel_stores[side]->energy_storage = fuel.current;
                } else {
                    // Out of fuel: the step is not taken.
                    pos->x = previous_x;
                    pos->y = previous_y;
                    vel->x = vel->y = Fixed::zero();
                    if (auto* steering = w.orders.components.get_component<GroundSteering>(entity_id)) steering->current_speed = Fixed::zero();
                    ++w.fuel.starved[side];
                }
            }
        }
        pos->z += motion::per_tick(vel->z);
        // Ground units follow the authoritative heightfield; aircraft and
        // vessels retain their own altitude/draft semantics.
        if (!aircraft && !vessel) {
            pos->z = w.terrain.height_at(pos->x, pos->y);
        }
        if (auto* off_road = w.orders.components.get_component<OffRoadWear>(entity_id)) {
            const Fixed driven = motion::length(pos->x - previous_x, pos->y - previous_y);
            if (driven > Fixed::zero()) {
                const bool on_road = navigation.traversal_cost(
                    navigation.to_grid_x(pos->x),
                    navigation.to_grid_y(pos->y)) < mow::sim::fixed_ratio(99, 100);
                const auto& settings = get_off_road_settings();
                const Fixed ground = on_road ? settings.road_wear_multiplier : Fixed::one();
                // A road march wears less by as much as it is faster.
                const Fixed march = road_marching ? tuning().road_march_wear_share : Fixed::one();
                const Fixed unit_factor = off_road_unit_factor(off_road->unit_type);
                off_road->distance_traveled += driven;
                off_road->accumulated += off_road_cost(driven, settings.wear_per_meter, ground, march, unit_factor);
                if (auto* material = w.orders.components.get_component<Material>(entity_id)) {
                    material->current = mow::sim::max(Amount::zero(), material->current -
                        off_road_cost(driven, settings.material_per_meter, ground, Fixed::one(), unit_factor));
                }
            }
        }
        if (auto* moved = w.orders.components.get_component<Aircraft>(entity_id)) {
            moved->x = pos->x;
            moved->y = pos->y;
        }
        w.spatial.update(entity_id, pos->x, pos->y);
        if (vessel) { vessel->x = pos->x; vessel->y = pos->y; }
        if (w.orders.components.get_component<Carrier>(entity_id)) {
            w.orders.logistics.update_recovery_facility_position(entity_id, pos->x, pos->y);
        }
        auto patrol = w.orders.orders.patrol_orders.find(entity_id);
        if (patrol != w.orders.orders.patrol_orders.end() && w.orders.orders.move_targets.find(entity_id) == w.orders.orders.move_targets.end()) {
            patrol->second.returning = !patrol->second.returning;
            const auto target_position = patrol->second.returning ? patrol->second.origin : patrol->second.destination;
            move_unit(w.orders, entity_id, target_position.x, target_position.y);
        }
    }
}

}  // namespace rts::movement
