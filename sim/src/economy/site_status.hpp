#pragma once
// Economy: every Materials site and fuel depot, its holder and who is on the way to take it.
#include <vector>

#include "ecs/component_manager.hpp"
#include "production/production_manager.hpp"
#include "simulation/fuel_supply.hpp"
#include "simulation/world_state.hpp"

namespace rts::economy {

std::vector<MaterialSiteStatus> material_sites(const ProductionManager& production, const SiteState& held,
                                               const ComponentManager& components);
std::vector<FuelDepotStatus> fuel_depots(const ProductionManager& production, const FuelState& fuel,
                                         const ComponentManager& components);

}  // namespace rts::economy
