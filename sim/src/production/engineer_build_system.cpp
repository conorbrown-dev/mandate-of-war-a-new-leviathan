#include "production/engineer_build_system.hpp"

#include "data/balance_rules.hpp"
#include "ecs/command_buffer.hpp"
#include "ecs/components/faction.hpp"
#include "simulation/motion_math.hpp"
#include "spatial/spatial_grid.hpp"
#include "units/unit_roster.hpp"

namespace rts::construction {

void engineer_build_system(const EngineerBuildWorld& w) {
    CommandBuffer finished;   // lists done with, taken off after the walk
    for (const EntityId engineer : w.walk.movement.components.view<EngineerBuilds>()) {  // ascending id
        auto& builds = w.walk.movement.components.get_component<EngineerBuilds>(engineer)->list;
        const auto* position = w.walk.movement.components.get_component<Position>(engineer);
        const auto* owner = w.walk.movement.components.get_component<Faction>(engineer);
        if (!position || !owner || units::is_dead(w.walk.movement.components, engineer)) {
            finished.remove<EngineerBuilds>(engineer);
            continue;
        }
        while (!builds.empty()) {
            PendingBuild& build = builds.front();
            if (!build.started && !start_engineer_build(w.walk, engineer, build)) {
                builds.erase(builds.begin());
                continue;
            }
            if (!motion::within(position->x - build.approach.x,
                                position->y - build.approach.y, balance_rules().orders.build_arrival_distance)) break;
            // Arrived: hand the order to the production line, under its usual rules.
            const bool placed = build.build_type >= 100
                ? queue_structure(w.sites, w.production, w.site, construction::faction_line(w.production, owner->faction_id), owner->faction_id,
                                  static_cast<uint8_t>(build.build_type - 100), build.target.x, build.target.y)
                : transport::order_unit(w.orders, owner->faction_id, static_cast<UnitType>(build.build_type), build.target.x, build.target.y);
            if (placed) w.log.placed.push_back({engineer, build.build_type, build.target});
            builds.erase(builds.begin());  // the next one, if any, starts on the next pass of this loop
        }
        if (builds.empty()) finished.remove<EngineerBuilds>(engineer);
    }
    finished.apply(w.walk.movement.components);
}

}  // namespace rts::construction
