#include "territory/installations.hpp"
#include "units/unit_groups.hpp"
#include "production/construction_system.hpp"

#include <algorithm>

#include "data/balance_rules.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/naval_vessel.hpp"
#include "production/build_grid.hpp"
#include "production/construction_sites.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/structure_sites.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::construction {

namespace {
// Ground units caught inside a structure's blocked ground step out to the nearest walkable ground
// beyond its footprint, so a builder is never sealed in.
void evict_ground_units(const ConstructionWorld& w, Fixed x, Fixed y, Fixed half_x, Fixed half_y) {
    // block_world_footprint closes every cell the footprint overlaps, which reaches at most a cell
    // beyond it.
    const Fixed cell = w.movement.grids.ground.cell_extent();
    const Fixed reach_x = half_x + cell;
    const Fixed reach_y = half_y + cell;
    for (const auto entity : w.spawn.components.view<Position, GroundSteering>(w.spawn.entities.get_entities())) {
        if (w.spawn.components.get_component<Aircraft>(entity) || w.spawn.components.get_component<NavalVessel>(entity)) continue;
        auto* position = w.spawn.components.get_component<Position>(entity);
        if (!position) continue;
        const Fixed at_x = position->x, at_y = position->y;
        if (mow::sim::abs(at_x - x) > reach_x || mow::sim::abs(at_y - y) > reach_y) continue;
        if (w.movement.grids.ground.is_walkable(w.movement.grids.ground.to_grid_x(position->x),
                                     w.movement.grids.ground.to_grid_y(position->y))) continue;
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
                if (!w.movement.grids.ground.is_walkable(w.movement.grids.ground.to_grid_x(out_x),
                                              w.movement.grids.ground.to_grid_y(out_y))) continue;
                position->x = out_x;
                position->y = out_y;
                w.spawn.spatial.update(entity, out_x, out_y);
                if (auto* steering = w.spawn.components.get_component<GroundSteering>(entity)) steering->current_speed = Fixed::zero();
                moved = true;
                break;
            }
        }
    }
}
// A structure's ground is closed to units and anyone on it moved off: from the moment its own
// construction job starts, and again (changing nothing) when it is finished.
void block_structure_ground(const ConstructionWorld& w, uint8_t structure_type, Fixed x, Fixed y) {
    const GridFootprint footprint = snap_structure(build_grid(w.movement.grids.ground), structure_type, x, y);
    if (footprint.cells_x == 0) return;
    w.movement.grids.ground.block_world_footprint(footprint.x, footprint.y, footprint.half_x, footprint.half_y);
    evict_ground_units(w, footprint.x, footprint.y, footprint.half_x, footprint.half_y);
}

// Structures whose own job made its first tick of progress this tick (production runs earlier in
// the same tick): after their earthworks, if they had any.
void block_started_structures(const ConstructionWorld& w) {
    for (const auto& [id, line] : w.production.production_lines) {   // in id order
        (void)id;
        if (line.active_jobs == 0 || line.queue.empty()) continue;
        const auto& entry = line.queue.front();
        if (entry.type != ConstructionQueueEntry::Type::BUILDING || entry.structure_type == EARTHWORKS_JOB ||
            entry.done_ticks != 1) continue;
        block_structure_ground(w, entry.structure_type, entry.target_x, entry.target_y);
    }
}
}  // namespace

void construction_system(const ConstructionWorld& w) {
    block_started_structures(w);
    // Spawn units for completed constructions
    auto& completed = w.production.completed_constructions;
    for (size_t index = 0; index < completed.size(); ++index) {
        const auto& comp = completed[index];
        if (comp.is_structure && comp.structure_type == EARTHWORKS_JOB) {
            for (auto& claim : w.sites.claims) {
                if (claim.x == comp.x && claim.y == comp.y) {
                    w.terrain.flatten_rect(claim.x, claim.y, claim.half_x, claim.half_y, claim.pad_height);
                    claim.earthworks_pending = false;
                    break;
                }
            }
            continue;
        }
        if (comp.is_structure) {
			// Its ground was closed when its job started; a job that started and finished in one
			// tick, or one from before, is closed now. Then anyone standing on it is moved off.
			block_structure_ground(w, comp.structure_type, comp.x, comp.y);
			w.sight.sources.push_back({comp.faction_id, comp.x, comp.y,
			                           structure_view_range(comp.structure_type), structure_eye_height(comp.structure_type)});
			if (w.power.active())
				w.power.add_structure_demand(static_cast<int>(comp.faction_id), structure_power_demand(comp.structure_type));
            if (comp.structure_type == 2)
                territory::add_installation(w.territory, comp.x, comp.y, InstallationType::AIRFIELD, comp.faction_id);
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
        if (w.spawn.map.theater.water_rules && !arriving_aircraft && !naval_unit && !construction::is_land_position(w.spawn.map, spawn_x, spawn_y)) {
            const auto line_id = construction::faction_line(w.production, comp.faction_id);
            const auto line_it = w.production.production_lines.find(line_id);
            if (line_it != w.production.production_lines.end()) {
                const auto storage_it = w.production.storages.find(line_it->second.storage_id);
                if (storage_it != w.production.storages.end()) {
                    spawn_x = storage_it->second.x;
                    spawn_y = storage_it->second.y;
                }
            }
        }
        const Fixed rally_x = arriving_aircraft ? w.movement.grids.ground.west_centre() - w.movement.grids.ground.cell_extent()
            : naval_unit ? spawn_x : spawn_x + Fixed::from_int(5 + static_cast<std::int64_t>(index) * 3);
        // Arriving winged aircraft enter well north/south of their runway,
        // already flying east. Recon flights retain their existing ingress.
        const bool runway_ferry = arriving_aircraft && proto->second.recon_loiter_ticks == 0;
        if (runway_ferry) {
            Fixed field_x, field_y;
            if (territory::active_installation_position(w.territory, comp.faction_id, InstallationType::AIRFIELD, field_x, field_y)) {
                const int ingress = balance_rules().air.ferry_ingress_offset_meters;
                spawn_y = field_y + Fixed::from_int(field_y >= Fixed::zero() ? ingress : -ingress);
            }
        }
        // A ground order comes off the line as its whole group (units/unit_groups.hpp).
        const auto spawned_id = units::spawn_group(w.spawn, rally_x, spawn_y, comp.unit_type, comp.faction_id);
        if (arriving_aircraft && spawned_id >= 0) {
            // This aircraft was manufactured at an external strategic airfield
            // and paid an operational ferry cost. It therefore enters the
            // tactical simulation already airborne; routing it through a local
            // takeoff queue strands it beyond the map boundary it must cross.
            if (auto* aircraft = w.spawn.components.get_component<Aircraft>(static_cast<EntityId>(spawned_id))) {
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
                ? mow::sim::clamp(comp.x, w.movement.grids.ground.west_centre(), w.movement.grids.ground.east_centre()) : comp.x;
            Fixed destination_y = flight_plan
                ? mow::sim::clamp(comp.y, w.movement.grids.ground.north_centre(), w.movement.grids.ground.south_centre()) : comp.y;
            if (!flight_plan) {
                // A ferried aircraft flies to its own airfield and lands there. ferry_flight_system
                // compares FerryFlight's airfield for equality, so both take the territory's
                // position as it is.
                Fixed field_x, field_y;
                if (territory::active_installation_position(w.territory, comp.faction_id, InstallationType::AIRFIELD, field_x, field_y)) {
                    destination_x = field_x;
                    destination_y = field_y;
                }
                FerryFlight flight;
                flight.airfield_x = destination_x;
                flight.airfield_y = destination_y;
                // Entering due east.
                flight.approach.emplace(rally_x, spawn_y, motion::Angle::from_raw(0x40000000u),
                                        destination_x, destination_y, proto->second.speed);
                w.movement.components.add_component(static_cast<EntityId>(spawned_id), flight);
            }
            if (flight_plan) {
                w.movement.components.add_component(static_cast<EntityId>(spawned_id),
                    ReconFlight{destination_x, destination_y, proto->second.recon_loiter_ticks});
            }
            movement::move_unit(w.movement, static_cast<EntityId>(spawned_id), destination_x, destination_y);
        }
    }
    w.production.completed_constructions.clear();
}

}  // namespace rts::construction
