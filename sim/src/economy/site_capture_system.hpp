#pragma once
// Economy: system "site_captures". Claiming a site reroutes its single shared Materials output to
// the claimant's command storage, once the unit sent there arrives.
#include "ecs/component_manager.hpp"
#include "production/production_manager.hpp"
#include "simulation/order_state.hpp"
#include "simulation/world_state.hpp"

namespace rts::economy {

struct SiteCaptureWorld {
    SiteState& sites;
    ProductionManager& production;
    ComponentManager& components;
    const OrderState& orders;
};

void site_capture_system(const SiteCaptureWorld& w);

}  // namespace rts::economy
