#include "territory/forward_base_system.hpp"

namespace rts::territory {

void forward_base_system(std::vector<TerritorialControlManager::InstallationData>& installations) {
    for (auto& installation : installations) {
        if (!installation.constructing) {
            continue;
        }
        if (++installation.construction_ticks >= forward_base_ready_ticks()) {
            installation.constructing = false;
            installation.built_tick = 1;
        }
    }
}

}  // namespace rts::territory
