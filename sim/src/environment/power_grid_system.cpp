#include "environment/power_grid_system.hpp"


namespace rts::environment {

void power_grid_system(PowerGrid& grid, ProductionState& production) {
    if (!grid.active()) return;
    grid.update();
    for (size_t side = 0; side < kSideCount; ++side) {
        const EntityId storage = construction::faction_storage(production, static_cast<FactionId>(side));
        if (storage == INVALID_ENTITY) continue;
        const PowerSupply supply = grid.supply(static_cast<int>(side));
        economy::set_tactical_power(production, storage, supply.generation_mw, supply.demand_mw);
    }
}

}  // namespace rts::environment
