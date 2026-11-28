#pragma once
// Production: system "engineer_builds". An engineer that has reached its site hands the order to
// the production line under its usual rules, and starts on its next one.
#include "production/construction_sites.hpp"
#include "production/engineer_orders.hpp"
#include "transport/delivery_orders.hpp"

namespace rts::construction {

struct EngineerBuildWorld {
    EngineerOrderWorld walk;
    ProductionManager& production;
    SiteState& sites;
    SiteView site;
    transport::TransportOrderWorld orders;   // a unit order may arrive by transport
    BuildLog& log;   // what was handed to the production line
};

void engineer_build_system(const EngineerBuildWorld& w);

}  // namespace rts::construction
