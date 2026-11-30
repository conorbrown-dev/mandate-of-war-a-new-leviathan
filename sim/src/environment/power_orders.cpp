#include "environment/power_orders.hpp"

#include <optional>
#include <vector>

#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/naval_vessel.hpp"
#include "mow/sim/trig.hpp"
#include "simulation/motion_math.hpp"
#include "spatial/spatial_grid.hpp"
#include "units/unit_roster.hpp"

namespace rts::environment {

// Where a unit goes to work on a station or line: the station itself, or the
// nearest stretch of the line it can stand on.
bool power_work_point(const PowerOrderView& w, EntityId unit, PowerOrder order, uint32_t target, Fixed& x, Fixed& y) {
    const auto* position = w.components.get_component<Position>(unit);
    if (!position) return false;
    const auto& navigation = movement::navigation_for(w.components, w.map.grids, unit);
    const auto reachable = [&](Fixed fx, Fixed fy) {
        return navigation.is_walkable(navigation.to_grid_x(fx), navigation.to_grid_y(fy)) &&
            (!w.map.theater.water_rules || construction::is_land_position(w.map, fx, fy));
    };
    if (order == PowerOrder::CAPTURE_STATION) {
        const PowerNode* node = w.grid.node(target);
        if (!node) return false;
        if (reachable(node->x, node->y)) { x = node->x; y = node->y; return true; }
        // A station's own ground may be blocked; stop beside it.
        for (const Fixed ring : {Fixed::from_int(15), Fixed::from_int(30)}) {
            for (int step = 0; step < 8; ++step) {
                const motion::Angle bearing = motion::Angle::from_raw(static_cast<std::uint32_t>(step) << 29);
                const Fixed px = node->x + mow::sim::cos(bearing) * ring;
                const Fixed py = node->y + mow::sim::sin(bearing) * ring;
                if (reachable(px, py)) { x = px; y = py; return true; }
            }
        }
        return false;
    }
    // A repair is done at the break; other work anywhere along the line.
    const PowerLine* line = w.grid.line(target);
    if (!line) return false;
    const bool at_break = order == PowerOrder::REPAIR_LINE;
    const Fixed from_x = at_break ? line->cut_x : position->x;
    const Fixed from_y = at_break ? line->cut_y : position->y;
    std::optional<Fixed> best;
    for (const auto& point : w.grid.sample_line(target, Fixed::from_int(20))) {
        const Fixed distance = motion::length(point[0] - from_x, point[1] - from_y);
        if ((best && distance >= *best) || !reachable(point[0], point[1])) continue;
        best = distance;
        x = point[0];
        y = point[1];
    }
    return best.has_value();
}

// Empty when the unit can be sent to do this now, else why not.
std::string power_order_refusal(const PowerOrderView& w, EntityId unit, PowerOrder order, uint32_t target) {
    const auto* faction = w.components.get_component<Faction>(unit);
    const auto* health = w.components.get_component<Health>(unit);
    if (!faction || !health || health->is_dead) return "NO UNIT TO SEND";
    if (w.components.get_component<Aircraft>(unit) || w.components.get_component<NavalVessel>(unit))
        return "GROUND UNIT REQUIRED";
    const int side = static_cast<int>(faction->faction_id);
    if (order == PowerOrder::CAPTURE_STATION) {
        const PowerNode* node = w.grid.node(target);
        if (!node || node->kind != PowerNodeKind::STATION) return "NO POWER STATION THERE";
        if (node->owner == side) return "POWER STATION ALREADY HELD";
    } else {
        const PowerLine* line = w.grid.line(target);
        if (!line) return "NO POWER LINE THERE";
        switch (order) {
            case PowerOrder::CAPTURE_LINE:
                if (!line->intact) return "POWER LINE IS DOWN // ENGINEER MUST REPAIR IT";
                if (line->owner == side) return "POWER LINE ALREADY HELD";
                break;
            case PowerOrder::SEVER_LINE:
                if (!line->intact) return "POWER LINE ALREADY DOWN";
                break;
            case PowerOrder::REPAIR_LINE: {
                if (line->intact) return "POWER LINE IS INTACT";
                if (line->repair_ticks_left > 0) return "POWER LINE REPAIR UNDER WAY";
                if (!units::is_construction_unit(w.components, unit)) return "ENGINEER REQUIRED TO REPAIR POWER LINES";
                const auto* funds = economy::tactical_resources(w.production, construction::faction_storage(w.production, faction->faction_id));
                if (!funds || funds->materials.current < w.grid.repair_cost(target)) return "INSUFFICIENT MATERIALS";
                break;
            }
            default:
                return "UNKNOWN POWER ORDER";
        }
    }
    Fixed x, y;
    if (!power_work_point(w, unit, order, target, x, y)) return "NO GROUND ROUTE TO IT";
    return {};
}

// Sends the unit to do the work; it acts when it arrives.
void order_power_work(const PowerCommandWorld& w, EntityId unit, uint32_t extra) {
    const auto order = static_cast<PowerOrder>((extra >> 16) & 0xFFu);
    const uint32_t target = extra & 0xFFFFu;
    Fixed x, y;
    if (!power_order_refusal(w.view, unit, order, target).empty() || !power_work_point(w.view, unit, order, target, x, y)) return;
    // One errand at a time: a new one replaces any capture the unit was on.
    std::erase_if(w.fuel.captures, [unit](const FuelCapture& capture) { return capture.unit == unit; });
    std::erase_if(w.sites.captures, [unit](const SiteCapture& capture) { return capture.unit == unit; });
    std::erase_if(w.work.tasks, [unit](const PowerTask& task) { return task.unit == unit; });
    w.work.tasks.push_back({unit, order, target, x, y});
    movement::move_unit(w.movement, unit, x, y);
}

}  // namespace rts::environment
