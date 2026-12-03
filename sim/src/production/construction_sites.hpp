#pragma once
// Production: where a structure or an engineer may be put, and queueing a structure there.

#include <cstdint>

#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"
#include "production/build_grid.hpp"
#include "production/production.hpp"
#include "simulation/structure_sites.hpp"
#include "simulation/terrain.hpp"
#include "simulation/world_state.hpp"

namespace rts::construction {

// The ground itself.
struct MapView {
    const NavigationGrids& grids;
    const Terrain& terrain;
    const TheaterState& theater;
};

// The ground and what already stands on it.
struct SiteView {
    MapView map;
    const SiteState& sites;
    const ProductionState& production;
    const EntityManager& entities;
    const ComponentManager& components;
};

bool is_land_position(const MapView& map, Fixed x, Fixed y);
// Whether a footprint overlaps a claimed site, or shares a height sample with one while either has
// earthworks to do (`needs_earthworks` for the new site, a claim's own flag for it).
bool site_claimed(const SiteView& view, Fixed x, Fixed y, Fixed half_x, Fixed half_y, bool needs_earthworks);
bool command_post_site_claimed(const SiteView& view, Fixed x, Fixed y, Fixed half_x, Fixed half_y, bool needs_earthworks);
BuildGrid map_build_grid(const MapView& map);
bool footprints_overlap(Fixed x, Fixed y, Fixed half_x, Fixed half_y, Fixed other_x, Fixed other_y,
                        Fixed other_half_x, Fixed other_half_y);
bool footprints_share_heights(const MapView& map, Fixed x, Fixed y, Fixed half_x, Fixed half_y, Fixed other_x,
                              Fixed other_y, Fixed other_half_x, Fixed other_half_y);
StructureSite assess_structure_ground(const MapView& map, uint8_t structure_type, Fixed x, Fixed y);
StructureSite assess_structure_site(const SiteView& view, uint8_t structure_type, Fixed x, Fixed y,
                                    bool check_command_post = true, bool check_site_claims = true);
bool structure_site_claimed(const SiteView& view, uint8_t structure_type, Fixed x, Fixed y);
bool queue_structure(SiteState& sites, ProductionState& production, const SiteView& view, EntityId line,
                     FactionId faction, uint8_t structure_type, Fixed x, Fixed y);
bool validate_engineer_placement(const MapView& map, Fixed x, Fixed y);

}  // namespace rts::construction
