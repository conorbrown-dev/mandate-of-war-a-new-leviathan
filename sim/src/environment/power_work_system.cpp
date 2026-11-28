#include "environment/power_work_system.hpp"

#include "data/balance_rules.hpp"
#include "ecs/components/faction.hpp"
#include "simulation/motion_math.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::environment {

void power_work_system(const PowerWorkSystemWorld& w) {
    if (!w.grid.active()) return;
    std::erase_if(w.work.tasks, [&w](const PowerTask& task) {
        const auto* position = w.components.get_component<Position>(task.unit);
        const auto* faction = w.components.get_component<Faction>(task.unit);
        const auto* health = w.components.get_component<Health>(task.unit);
        if (!position || !faction || (health && health->is_dead)) return true;
        const int side = static_cast<int>(faction->faction_id);
        const PowerNode* station = task.order == PowerOrder::CAPTURE_STATION ? w.grid.node(task.target) : nullptr;
        const Fixed px = position->x, py = position->y;
        const auto at = [px, py](Fixed x, Fixed y) { return motion::within(x - px, y - py, balance_rules().power.work_radius); };
        const auto at_line = [&] {
            const auto distance = w.grid.distance_to_line(task.target, px, py);
            return distance && *distance <= balance_rules().power.work_radius;
        };
        const bool arrived = station
            ? at(station->x, station->y) || at(task.x, task.y)
            : task.order == PowerOrder::REPAIR_LINE ? at(task.x, task.y) : at_line();
        if (arrived) {
            switch (task.order) {
                case PowerOrder::CAPTURE_STATION: w.grid.capture_station(task.target, side); break;
                case PowerOrder::CAPTURE_LINE: w.grid.capture_line(task.target, side); break;
                case PowerOrder::SEVER_LINE: w.grid.sever_line(task.target, px, py); break;
                case PowerOrder::REPAIR_LINE: {
                    const PowerLine* line = w.grid.line(task.target);
                    if (!line || line->intact || line->repair_ticks_left > 0) break;
                    // Paid when the work starts, like any construction.
                    if (!w.production.deduct_faction_resources(faction->faction_id, w.grid.repair_cost(task.target), Amount::zero())) {
                        w.work.notices[static_cast<size_t>(side)] = "POWER LINE REPAIR REFUSED // INSUFFICIENT MATERIALS";
                        break;
                    }
                    w.grid.begin_repair(task.target, side);
                    w.work.notices[static_cast<size_t>(side)].clear();
                    break;
                }
            }
            return true;
        }
        // A unit sent elsewhere, or one that has stopped short, gives up.
        const auto target = w.orders.move_targets.find(task.unit);
        return target == w.orders.move_targets.end() ||
            !motion::within(task.x - target->second.arrival.x, task.y - target->second.arrival.y,
                            balance_rules().power.work_radius);
    });
}

}  // namespace rts::environment
