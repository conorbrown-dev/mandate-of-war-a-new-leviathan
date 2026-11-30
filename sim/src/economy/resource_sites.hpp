#pragma once
// Economy: the resource sites of a map (Materials sites and fuel depots) and the extractors that
// draw from them.

#include "ecs/components/production.hpp"
#include "ecs/entity.hpp"
#include "production/production_state.hpp"
#include "simulation/number_types.hpp"

namespace rts::economy {

void add_resource_node(ProductionState& state, EntityId node_id, const ResourceNode& node);
// The extractor a harvest order at (x, y) works, made if the nearest site is close enough.
bool find_or_create_extractor(ProductionState& state, Fixed x, Fixed y, EntityId& extractor_id, EntityId& node_id);
// The resource site a click at (x, y) means, or INVALID_ENTITY: the nearest within the claim radius.
EntityId resource_site_at(const ProductionState& state, Fixed x, Fixed y);
bool remove_resource_site(ProductionState& state, Fixed x, Fixed y);

// Fuel depots are ENERGY nodes: finite stores, not ground to extract from.
EntityId fuel_depot_at(const ProductionState& state, Fixed x, Fixed y);
EntityId fuel_depot_holder(const ProductionState& state, EntityId depot_id);
// Connects a depot to a store. A depot that is not drawing keeps its stock until it is captured.
void connect_depot(ProductionState& state, EntityId depot_id, EntityId storage_id, bool drawing);

}  // namespace rts::economy
