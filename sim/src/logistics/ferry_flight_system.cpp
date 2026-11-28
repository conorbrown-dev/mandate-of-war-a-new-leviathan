#include "logistics/ferry_flight_system.hpp"

#include <algorithm>
#include <array>
#include <utility>
#include <vector>

#include "data/balance_rules.hpp"
#include "ecs/command_buffer.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "mow/sim/trig.hpp"
#include "simulation/airfield_approach.hpp"
#include "simulation/legacy_float.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/number_types.hpp"
#include "units/unit_roster.hpp"

namespace rts::air {

void ferry_flight_system(const FerryFlightWorld& w) {
    std::vector<EntityId> departed;
    const Fixed map_edge = w.movement.grids.ground.west_centre();
    CommandBuffer finished;   // flights over, taken off after the walk
    for (const EntityId plane : w.movement.components.view<FerryFlight>()) {   // ascending id
        FerryFlight& flight = *w.movement.components.get_component<FerryFlight>(plane);
        auto* position = w.movement.components.get_component<Position>(plane);
        auto* aircraft = w.movement.components.get_component<Aircraft>(plane);
        const auto* owner = w.movement.components.get_component<Faction>(plane);
        if (flight.landed && aircraft && aircraft->status == Aircraft::Status::ON_GROUND && !units::is_dead(w.movement.components, plane)) continue;
        if (flight.taxiing && position && aircraft && flight.approach && !units::is_dead(w.movement.components, plane)) {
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
            position->z = w.terrain.height_at(position->x, position->y);
            aircraft->x = position->x;
            aircraft->y = position->y;
            flight.approach->pose.x = position->x;
            flight.approach->pose.y = position->y;
            flight.approach->pose.altitude = Fixed::zero();
            flight.approach->pose.speed = Fixed::from_int(flight.taxi_leg < route.size() ? 8 : 0);
            w.spatial.update(plane, position->x, position->y);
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
        if (!position || !aircraft || !owner || units::is_dead(w.movement.components, plane) ||
            aircraft->status != Aircraft::Status::AIRBORNE) {
            finished.remove<FerryFlight>(plane);
            continue;
        }
        Fixed field_x, field_y;
        const bool have_airfield = !flight.leaving &&
            movement::nearest_friendly_airfield(w.movement.territory, owner->faction_id, position->x, position->y, field_x, field_y);
        const Fixed airfield_x = field_x, airfield_y = field_y;
        if (!have_airfield && flight.sortie) {
            finished.remove<FerryFlight>(plane);  // nowhere to land: back to orbiting
            continue;
        }
        if (!have_airfield) {
            // No airfield to land on: keep flying out of the theatre rather than loiter.
            flight.leaving = true;
            if (position->x <= map_edge + w.movement.grids.ground.cell_extent()) {
                departed.push_back(plane);
                finished.remove<FerryFlight>(plane);
            } else if (!w.movement.components.get_component<MoveTarget>(plane)) {
                movement::move_unit(w.movement, plane, map_edge, position->y);
            }
            continue;
        }
        if (!flight.approach || flight.airfield_x != airfield_x || flight.airfield_y != airfield_y) {
            const auto* data = w.movement.components.get_component<UnitData>(plane);
            // A plane ferried in enters due east.
            const motion::Angle heading = flight.sortie ? movement::unit_heading(w.movement.components, plane) : motion::Angle::from_raw(0x40000000u);
            flight.approach.emplace(position->x, position->y, heading, airfield_x, airfield_y,
                                    data ? data->speed : aircraft->cruise_speed);
            flight.airfield_x = airfield_x;
            flight.airfield_y = airfield_y;
            w.movement.components.remove_component<AirOrbit>(plane);
            w.movement.components.remove_component<MoveTarget>(plane);
            w.movement.components.remove_component<MoveQueue>(plane);
        }
        flight.approach->advance();
        const auto& pose = flight.approach->pose;
        position->x = pose.x;
        position->y = pose.y;
        position->z = w.terrain.height_at(pose.x, pose.y) + pose.altitude;
        aircraft->x = pose.x;
        aircraft->y = pose.y;
        if (auto* velocity = w.movement.components.get_component<Velocity>(plane)) {
            velocity->x = mow::sim::sin(pose.heading) * pose.speed;
            velocity->y = mow::sim::cos(pose.heading) * pose.speed;
            velocity->z = Fixed::zero();
        }
        w.spatial.update(plane, pose.x, pose.y);
        if (pose.finished) {
            int slot = 0;
            // Reuse a slot vacated by a sortie, but never one still occupied.
            const auto slot_taken = [&](int wanted) {
                for (const EntityId parked : w.movement.components.view<FerryFlight>()) {
                    const FerryFlight& other = *w.movement.components.get_component<FerryFlight>(parked);
                    if (parked != plane && other.parking_slot == wanted &&
                        other.airfield_x == flight.airfield_x && other.airfield_y == flight.airfield_y &&
                        (other.landed || other.taxiing)) return true;
                }
                return false;
            };
            while (slot_taken(slot)) ++slot;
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
    finished.apply(w.movement.components);
    for (const auto plane : departed) units::destroy_unit(w.removal, plane);
}

}  // namespace rts::air
