#pragma once
// Production: where a structure or an engineer may be put, and queueing a structure there.

#include <cstdint>

#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"
#include "production/production_manager.hpp"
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
    const ProductionManager& production;
    const EntityManager& entities;
    const ComponentManager& components;
};

bool is_land_position(const MapView& map, Fixed x, Fixed y);
bool site_claimed(const SiteView& view, Fixed x, Fixed y, Fixed half_x, Fixed half_y);
bool command_post_site_claimed(const SiteView& view, Fixed x, Fixed y, Fixed half_x, Fixed half_y);
StructureSite assess_structure_ground(const MapView& map, uint8_t structure_type, Fixed x, Fixed y);
StructureSite assess_structure_site(const SiteView& view, uint8_t structure_type, Fixed x, Fixed y,
                                    bool check_command_post = true, bool check_site_claims = true);
bool structure_site_claimed(const SiteView& view, uint8_t structure_type, Fixed x, Fixed y);
bool queue_structure(SiteState& sites, ProductionManager& production, const SiteView& view, EntityId line,
                     FactionId faction, uint8_t structure_type, Fixed x, Fixed y);
bool validate_engineer_placement(const MapView& map, Fixed x, Fixed y);

}  // namespace rts::construction
