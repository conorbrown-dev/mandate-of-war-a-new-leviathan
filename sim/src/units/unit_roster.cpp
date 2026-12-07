#include "units/unit_roster.hpp"

#include "combat/legacy_timing.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/naval_vessel.hpp"
#include "ecs/components/off_road.hpp"
#include "ecs/components/resources.hpp"
#include "ecs/components/weapon.hpp"
#include "units/unit_groups.hpp"
#include "util/host_io.hpp"

namespace rts::units {

// Counts each side's living units afresh, an infantry formation by its figures (units/unit_groups.hpp).
void refresh_unit_counts(UnitRoster& roster, const ComponentManager& components, const EntityManager& entities) {
    roster.counts.fill(0);
    for (const auto entity : components.view<Faction, UnitData>(entities.get_entities())) {
        const auto index = static_cast<size_t>(components.get_component<Faction>(entity)->faction_id);
        const auto* health = components.get_component<Health>(entity);
        if (index < kSideCount && (!health || !health->is_dead))
            roster.counts[index] += cap_weight(static_cast<UnitType>(components.get_component<UnitData>(entity)->unit_type));
    }
}

int unit_count(const UnitRoster& roster, FactionId faction_id) {
    const auto index = static_cast<size_t>(faction_id);
    return index < kSideCount ? roster.counts[index] : 0;
}

// A unit of a catalog type. Returns -1 without creating anything when the unit would take the faction
// over its unit cap, the type is unknown or the unit cannot stand there.
int create_unit_with_type(const SpawnWorld& w, Fixed x, Fixed y, UnitType unit_type, FactionId faction_id) {
    if (unit_count(w.roster, faction_id) + cap_weight(unit_type) > unit_cap(w.roster)) {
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
    if (proto.construction_unit && !construction::validate_engineer_placement(w.map, x, y)) {
        return -1;
    }
    const auto& navigation = proto.is_naval ? w.map.grids.naval : w.map.grids.ground;
    // The edges of the theatre, a cell beyond the outermost cell centres.
    const Fixed cell = navigation.cell_extent();
    const bool inside_theater = x >= navigation.west_centre() - cell && x <= navigation.east_centre() + cell &&
        y >= navigation.north_centre() - cell && y <= navigation.south_centre() + cell;
    // Runway aircraft are ferried into the theater from an external airfield;
    // their initial off-map position is intentionally outside the land/naval
    // spawn masks and must not be treated as a water spawn.
    if (w.map.theater.water_rules && inside_theater && !proto.is_aircraft &&
        !navigation.is_walkable(navigation.to_grid_x(x), navigation.to_grid_y(y))) return -1;

    Entity entity = w.entities.create_entity();
    if (static_cast<size_t>(faction_id) < kSideCount) w.roster.counts[static_cast<size_t>(faction_id)] += cap_weight(proto);
    
    Position pos = {x, y, w.map.terrain.height_at(x, y)};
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
    
    w.components.add_component(entity.id, pos);
    w.components.add_component(entity.id, vel);
    w.components.add_component(entity.id, hp);
    w.components.add_component(entity.id, mat);
    w.components.add_component(entity.id, faction);
    w.components.add_component(entity.id, wep);
    w.components.add_component(entity.id, UnitData{proto.speed, proto.view_range, static_cast<int>(unit_type), proto.intel_range, proto.flight_altitude});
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
        w.components.add_component(entity.id, steering);
        w.components.add_component(entity.id, OffRoadWear{Amount::zero(), Fixed::zero(), unit_type});
    }

    // Territorial capabilities are authored with the unit prototype. Keep a
    // small compatibility fallback for older content files that predate the
    // optional capabilities array.
    if (!proto.capabilities.empty()) {
        for (const auto capability : proto.capabilities) {
            assign_capability(w.components, entity.id, capability);
        }
    } else {
        assign_capability(w.components, entity.id, SeizureCapability::SEIZURE);
        assign_capability(w.components, entity.id, SeizureCapability::SECURE);
        assign_capability(w.components, entity.id, SeizureCapability::DEFEND);
    }
    if (proto.is_naval) {
        const Amount bunker = proto.operational_energy;
        w.components.add_component(entity.id, NavalVessel{x, y, bunker, bunker, proto.energy_consumption_rate, false});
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
        w.components.add_component(entity.id, aircraft);
    }
    
    w.spatial.insert(entity.id, x, y);
    
    return static_cast<int>(entity.id);
}

bool is_construction_unit(const ComponentManager& components, EntityId entity) {
    const auto* data = components.get_component<UnitData>(entity);
    if (!data) return false;
    const auto prototype = get_unit_prototypes().find(static_cast<UnitType>(data->unit_type));
    return prototype != get_unit_prototypes().end() && prototype->second.construction_unit;
}

}  // namespace rts::units
