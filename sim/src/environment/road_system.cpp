#include "environment/road_system.hpp"

#include <algorithm>

#include "data/balance_rules.hpp"
#include "ecs/components/faction.hpp"
#include "simulation/motion_math.hpp"
#include "spatial/spatial_grid.hpp"

namespace rts::environment {

// How many equal steps cover `length` so that none is longer than half a cell.
std::int64_t half_cell_steps(Fixed length, Fixed cell) {
    return (2 * length.raw() + cell.raw() - 1) / cell.raw();
}

// Whether a road may run straight between two points: its length, its ground and its slope.
bool validate_road_placement(const construction::MapView& map, Fixed start_x, Fixed start_y, Fixed end_x, Fixed end_y) {
    const Fixed length = motion::length(end_x - start_x, end_y - start_y);
    if (length < map.grids.ground.cell_extent() || length > balance_rules().orders.maximum_road_length) return false;

    const std::int64_t samples = std::max<std::int64_t>(2, half_cell_steps(length, map.grids.ground.cell_extent()));
    Fixed previous_height = map.terrain.height_at(start_x, start_y);
    for (std::int64_t index = 0; index <= samples; ++index) {
        const Fixed x = motion::along(start_x, end_x, index, samples);
        const Fixed y = motion::along(start_y, end_y, index, samples);
        if (!construction::is_land_position(map, x, y) ||
            !map.grids.ground.is_walkable(map.grids.ground.to_grid_x(x), map.grids.ground.to_grid_y(y))) return false;
        const Fixed height = map.terrain.height_at(x, y);
        // No step may rise or fall more than it runs: rise > length / samples, without dividing.
        if (index > 0 && mow::sim::mul_div(mow::sim::abs(height - previous_height), samples, 1) > length) return false;
        previous_height = height;
    }
    return true;
}

// A finished road is cheaper to drive along.
void apply_completed_road(Pathfinding& ground, const RoadSegment& segment) {
    const Fixed cell = ground.cell_extent();
    const Fixed length = motion::length(segment.end_x - segment.start_x, segment.end_y - segment.start_y);
    const std::int64_t samples = std::max<std::int64_t>(2, half_cell_steps(length, cell));
    // The cells a road's width reaches either side, rounded up.
    const int cell_radius = static_cast<int>(std::max<std::int64_t>(0, (segment.width.raw() + cell.raw() - 1) / cell.raw()));
    for (std::int64_t index = 0; index <= samples; ++index) {
        const int center_x = ground.to_grid_x(motion::along(segment.start_x, segment.end_x, index, samples));
        const int center_y = ground.to_grid_y(motion::along(segment.start_y, segment.end_y, index, samples));
        for (int row = center_y - cell_radius; row <= center_y + cell_radius; ++row) {
            for (int column = center_x - cell_radius; column <= center_x + cell_radius; ++column) {
                if (ground.is_walkable(column, row)) {
                    ground.set_traversal_cost(column, row, get_road_settings().traversal_cost);
                }
            }
        }
    }
}

// An engineer starts a road: paid now, drawn and driven on when it is finished.
bool queue_road(const RoadOrderWorld& w, EntityId engineer, FactionId owner, Fixed start_x, Fixed start_y,
                Fixed end_x, Fixed end_y) {
    if (!w.entities.is_alive(engineer) ||
        w.components.get_component<GroundSteering>(engineer) == nullptr) return false;
    const auto* faction = w.components.get_component<Faction>(engineer);
    if (!faction || faction->faction_id != owner || !validate_road_placement(w.map, start_x, start_y, end_x, end_y)) return false;

    if (!construction::deduct_faction_resources(w.production, owner, get_road_settings().material_cost, Amount::zero())) return false;
    return w.roads.queue(engineer, owner, start_x, start_y, end_x, end_y,
                               road_build_seconds(motion::length(end_x - start_x, end_y - start_y)));
}

void road_system(RoadNetwork& roads, Pathfinding& ground) {
    for (const auto& completed_road : roads.update()) {
        apply_completed_road(ground, completed_road);
    }
}

}  // namespace rts::environment
