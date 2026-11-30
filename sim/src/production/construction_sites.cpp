#include "production/construction_sites.hpp"

#include "data/balance_rules.hpp"
#include "spatial/spatial_grid.hpp"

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

bool site_claimed(const SiteView& view, Fixed x, Fixed y, Fixed half_x, Fixed half_y) {
    // Levelling moves whole height cells, so keep one cell of clearance from
    // ground another structure already stands on.
    const Fixed margin = view.map.grids.ground.cell_extent();
    for (const auto& claim : view.sites.claims) {
        if (mow::sim::abs(claim.x - x) < claim.half_x + half_x + margin &&
            mow::sim::abs(claim.y - y) < claim.half_y + half_y + margin) {
            return true;
        }
    }
    return false;
}

bool command_post_site_claimed(const SiteView& view, Fixed x, Fixed y, Fixed half_x, Fixed half_y) {
    const Fixed two = Fixed::from_int(2);
    for (size_t index = 0; index < kSideCount; ++index) {
        const EntityId base = construction::faction_line(view.production, static_cast<FactionId>(index));
        if (base == INVALID_ENTITY || !view.entities.is_alive(base)) continue;
        if (mow::sim::abs(position_x(view.components, base) - x) < balance_rules().structures.observers.command_post_footprint_x / two + half_x &&
            mow::sim::abs(position_y(view.components, base) - y) < balance_rules().structures.observers.command_post_footprint_y / two + half_y) {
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

    const Fixed half_x = rules.footprint_x / Fixed::from_int(2);
    const Fixed half_y = rules.footprint_y / Fixed::from_int(2);
    const Fixed sample_x = rules.footprint_x / Fixed::from_int(4);
    const Fixed sample_y = rules.footprint_y / Fixed::from_int(4);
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
    const StructureSiteRules rules = structure_site_rules(structure_type);
    if (rules.footprint_x <= Fixed::zero()) return StructureSite{};

    const Fixed half_x = rules.footprint_x / Fixed::from_int(2);
    const Fixed half_y = rules.footprint_y / Fixed::from_int(2);
    if ((check_site_claims && site_claimed(view, x, y, half_x, half_y)) ||
        (check_command_post && command_post_site_claimed(view, x, y, half_x, half_y))) return StructureSite{};
    return assess_structure_ground(view.map, structure_type, x, y);
}

// Whether the footprint overlaps ground another structure or a command post stands on.
bool structure_site_claimed(const SiteView& view, uint8_t structure_type, Fixed x, Fixed y) {
    const StructureSiteRules rules = structure_site_rules(structure_type);
    if (rules.footprint_x <= Fixed::zero()) return false;
    const Fixed half_x = rules.footprint_x / Fixed::from_int(2);
    const Fixed half_y = rules.footprint_y / Fixed::from_int(2);
    return site_claimed(view, x, y, half_x, half_y) || command_post_site_claimed(view, x, y, half_x, half_y);
}

// Queues the structure, with an earthworks job first when the ground needs it.
bool queue_structure(SiteState& sites, ProductionState& production, const SiteView& view, EntityId line,
                     FactionId faction, uint8_t structure_type, Fixed x, Fixed y) {
    const StructureSite site = assess_structure_site(view, structure_type, x, y);
    if (!site.buildable) return false;
    if (!construction::can_queue_structure(production, line, faction, structure_type, site.material, site.fuel, site.earthworks ? 1 : 0)) {
        return false;
    }
    if (site.earthworks) {
        construction::queue_earthworks(production, line, faction, structure_type, x, y, site.material, site.fuel, site.seconds);
    }
    construction::queue_structure(production, line, faction, structure_type, x, y);
    const StructureSiteRules rules = structure_site_rules(structure_type);
    sites.claims.push_back({x, y, rules.footprint_x / Fixed::from_int(2), rules.footprint_y / Fixed::from_int(2), site.pad_height});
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
