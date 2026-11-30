#include "territory/installations.hpp"
#include "territory/forward_base_order.hpp"

#include "data/balance_rules.hpp"
#include "ecs/components/faction.hpp"

namespace rts::territory {

void install_forward_base(const ComponentManager& components, ProductionState& production,
                          TerritoryState& territory, EntityId entity, Fixed x, Fixed y, InstallationType type) {
    const auto* faction = components.get_component<Faction>(entity);
    if (!faction) return;
    const ForwardBaseRules& forward_base = balance_rules().forward_base;
    if (!construction::deduct_faction_resources(production, faction->faction_id, forward_base.material_cost, forward_base.fuel_cost)) return;
    territory::add_installation(territory, x, y, type, faction->faction_id);
}

}  // namespace rts::territory
