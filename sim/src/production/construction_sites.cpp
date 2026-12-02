#include "production/construction_sites.hpp"

#include "data/balance_rules.hpp"
#include "spatial/spatial_grid.hpp"
#include "production/build_grid.hpp"

namespace rts::construction {

namespace {
Fixed position_x(const ComponentManager& components, EntityId entity) {
    const auto* position = components.get_component<Position>(entity);
    return position ? position->x : Fixed::zero();
}
Fixed position_y(const ComponentManager& components, EntityId entity) {
    const auto* position = components.get_component<Position>(entity);
    return position ? position->y : Fixed::zero();
}
}  // namespace

// Under the water rules only ground set as land is land; otherwise everywhere is.
bool is_land_position(const MapView& map, Fixed x, Fixed y) {
    if (!map.theater.water_rules) return true;
    return map.grids.ground.is_walkable(map.grids.ground.to_grid_x(x), map.grids.ground.to_grid_y(y));
}

BuildGrid map_build_grid(const MapView& map) { return build_grid(map.grids.ground); }

// Whether two footprints overlap. Footprints may meet edge to edge, as on any grid.
bool footprints_overlap(Fixed x, Fixed y, Fixed half_x, Fixed half_y, Fixed other_x, Fixed other_y,
                        Fixed other_half_x, Fixed other_half_y) {
    return mow::sim::abs(other_x - x) < other_half_x + half_x && mow::sim::abs(other_y - y) < other_half_y + half_y;
}

// Whether two footprints touch a common height sample, which earthworks at either would move.
bool footprints_share_heights(const MapView& map, Fixed x, Fixed y, Fixed half_x, Fixed half_y, Fixed other_x,
                              Fixed other_y, Fixed other_half_x, Fixed other_half_y) {
    return map.terrain.sample_span(x, y, half_x, half_y)
        .shares_with(map.terrain.sample_span(other_x, other_y, other_half_x, other_half_y));
}

bool site_claimed(const SiteView& view, Fixed x, Fixed y, Fixed half_x, Fixed half_y, bool needs_earthworks) {
    for (const auto& claim : view.sites.claims) {
        if (footprints_overlap(x, y, half_x, half_y, claim.x, claim.y, claim.half_x, claim.half_y)) return true;
        // Levelling sets whole height samples, so ground still to be levelled shares none.
        if ((needs_earthworks || claim.earthworks_pending) &&
            footprints_share_heights(view.map, x, y, half_x, half_y, claim.x, claim.y, claim.half_x, claim.half_y)) {
            return true;
        }
    }
    return false;
}

bool command_post_site_claimed(const SiteView& view, Fixed x, Fixed y, Fixed half_x, Fixed half_y, bool needs_earthworks) {
    const BuildGrid grid = map_build_grid(view.map);
    for (size_t index = 0; index < kSideCount; ++index) {
        const EntityId base = construction::faction_line(view.production, static_cast<FactionId>(index));
        if (base == INVALID_ENTITY || !view.entities.is_alive(base)) continue;
        // The post stands off the grid; it holds every build cell its footprint touches.
        const GridFootprint post = command_post_cells(grid, position_x(view.components, base), position_y(view.components, base));
        if (footprints_overlap(x, y, half_x, half_y, post.x, post.y, post.half_x, post.half_y)) return true;
        if (needs_earthworks && footprints_share_heights(view.map, x, y, half_x, half_y, post.x, post.y, post.half_x, post.half_y)) {
            return true;
        }
    }
    return false;
}

// The ground alone: whether a structure could stand here if nothing else did, and what levelling
// the ground would take.
StructureSite assess_structure_ground(const MapView& map, uint8_t structure_type, Fixed x, Fixed y) {
    StructureSite site{};
    const StructureSiteRules rules = structure_site_rules(structure_type);
    if (rules.footprint_x <= Fixed::zero()) return site;

    // The footprint in whole build cells, measured over (x, y).
    const GridFootprint cells = snap_structure(map_build_grid(map), structure_type, x, y);
    if (cells.cells_x == 0) return site;
    const Fixed half_x = cells.half_x;
    const Fixed half_y = cells.half_y;
    const Fixed sample_x = half_x / Fixed::from_int(2);
    const Fixed sample_y = half_y / Fixed::from_int(2);
    const Fixed half_cell = map.grids.ground.cell_extent() / Fixed::from_int(2);
    const Fixed west = map.grids.ground.west_centre() - half_cell;
    const Fixed east = map.grids.ground.east_centre() + half_cell;
    const Fixed north = map.grids.ground.north_centre() - half_cell;
    const Fixed south = map.grids.ground.south_centre() + half_cell;
    SiteHeights heights{};
    const auto at = [&heights](int row, int column) -> Fixed& { return heights[static_cast<size_t>(row * 5 + column)]; };
    Fixed total_height;
    for (int row = 0; row < 5; ++row) {
        for (int column = 0; column < 5; ++column) {
            const Fixed sample_world_x = x - half_x + sample_x * Fixed::from_int(column);
            const Fixed sample_world_y = y - half_y + sample_y * Fixed::from_int(row);
            if (sample_world_x < west || sample_world_x > east || sample_world_y < north || sample_world_y > south) return site;
            if (!is_land_position(map, sample_world_x, sample_world_y)) return site;
            at(row, column) = map.terrain.height_at(sample_world_x, sample_world_y);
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

StructureSite assess_structure_site(const SiteView& view, uint8_t structure_type, Fixed x, Fixed y,
                                    bool check_command_post, bool check_site_claims) {
    const GridFootprint cells = snap_structure(map_build_grid(view.map), structure_type, x, y);
    if (cells.cells_x == 0) return StructureSite{};
    const StructureSite ground = assess_structure_ground(view.map, structure_type, x, y);
    if (!ground.buildable) return StructureSite{};
    if ((check_site_claims && site_claimed(view, x, y, cells.half_x, cells.half_y, ground.earthworks)) ||
        (check_command_post && command_post_site_claimed(view, x, y, cells.half_x, cells.half_y, ground.earthworks))) {
        return StructureSite{};
    }
    return ground;
}

// Whether the footprint overlaps ground another structure or a command post stands on, or would
// share a height sample with ground being levelled.
bool structure_site_claimed(const SiteView& view, uint8_t structure_type, Fixed x, Fixed y) {
    const GridFootprint cells = snap_structure(map_build_grid(view.map), structure_type, x, y);
    if (cells.cells_x == 0) return false;
    const bool earthworks = assess_structure_ground(view.map, structure_type, x, y).earthworks;
    return site_claimed(view, x, y, cells.half_x, cells.half_y, earthworks) ||
           command_post_site_claimed(view, x, y, cells.half_x, cells.half_y, earthworks);
}

// Queues the structure, with an earthworks job first when the ground needs it.
bool queue_structure(SiteState& sites, ProductionState& production, const SiteView& view, EntityId line,
                     FactionId faction, uint8_t structure_type, Fixed x, Fixed y) {
    // Sites arrive snapped (the order is snapped as it enters the simulation); anything else is refused.
    const BuildGrid grid = map_build_grid(view.map);
    if (!on_build_grid(grid, structure_type, x, y)) return false;
    const StructureSite site = assess_structure_site(view, structure_type, x, y);
    if (!site.buildable) return false;
    if (!construction::can_queue_structure(production, line, faction, structure_type, site.material, site.fuel, site.earthworks ? 1 : 0)) {
        return false;
    }
    if (site.earthworks) {
        construction::queue_earthworks(production, line, faction, structure_type, x, y, site.material, site.fuel, site.seconds);
    }
    construction::queue_structure(production, line, faction, structure_type, x, y);
    const GridFootprint cells = snap_structure(grid, structure_type, x, y);
    sites.claims.push_back({x, y, cells.half_x, cells.half_y, site.pad_height, site.earthworks});
    return true;
}

bool validate_engineer_placement(const MapView& map, Fixed x, Fixed y) {
    if (!is_land_position(map, x, y) ||
        !map.grids.ground.is_walkable(map.grids.ground.to_grid_x(x), map.grids.ground.to_grid_y(y))) {
        return false;
    }

    // A construction unit needs one usable local building footprint. Requiring
    // valid road probes in both axes rejected otherwise healthy slopes and
    // made engineer spawning much stricter than normal play.
    const StructureSite site = assess_structure_ground(map, 0, x, y);
    return site.buildable && !site.earthworks;
}

}  // namespace rts::construction
