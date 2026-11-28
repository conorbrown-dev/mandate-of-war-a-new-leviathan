#include "production/engineer_build_system.hpp"

#include "data/balance_rules.hpp"
#include "ecs/components/faction.hpp"
#include "simulation/motion_math.hpp"
#include "spatial/spatial_grid.hpp"
#include "units/unit_roster.hpp"

namespace rts::construction {

void engineer_build_system(const EngineerBuildWorld& w) {
    std::vector<EntityId> finished;
    for (auto& [engineer, builds] : w.walk.movement.orders.pending_builds) {  // ascending id
        const auto* position = w.walk.movement.components.get_component<Position>(engineer);
        const auto* owner = w.walk.movement.components.get_component<Faction>(engineer);
        if (!position || !owner || units::is_dead(w.walk.movement.components, engineer)) {
            finished.push_back(engineer);
            continue;
        }
        while (!builds.empty()) {
            PendingBuild& build = builds.front();
            if (!build.started && !start_engineer_build(w.walk, engineer, build)) {
                builds.pop_front();
                continue;
            }
            if (!motion::within(position->x - build.approach.x,
                                position->y - build.approach.y, balance_rules().orders.build_arrival_distance)) break;
            // Arrived: hand the order to the production line, under its usual rules.
            const bool placed = build.build_type >= 100
                ? queue_structure(w.sites, w.production, w.site, w.production.faction_line(owner->faction_id), owner->faction_id,
                                  static_cast<uint8_t>(build.build_type - 100), build.target.x, build.target.y)
                : transport::order_unit(w.orders, owner->faction_id, static_cast<UnitType>(build.build_type), build.target.x, build.target.y);
            if (placed) w.walk.movement.orders.placed_builds.push_back({engineer, build.build_type, build.target});
            builds.pop_front();  // the next one, if any, starts on the next pass of this loop
        }
        if (builds.empty()) finished.push_back(engineer);
    }
    for (const EntityId engineer : finished) w.walk.movement.orders.pending_builds.erase(engineer);
}

}  // namespace rts::construction
