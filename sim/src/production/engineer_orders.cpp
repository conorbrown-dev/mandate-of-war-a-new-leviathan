#include "production/engineer_orders.hpp"

#include "data/balance_rules.hpp"
#include "ecs/components/faction.hpp"
#include "simulation/motion_math.hpp"
#include "simulation/movement_tuning.hpp"
#include "simulation/number_types.hpp"
#include "simulation/structure_sites.hpp"
#include "spatial/spatial_grid.hpp"
#include "util/host_io.hpp"

namespace rts::construction {

namespace {
// Nearer the site than this (the root of 0.001 m), the engineer has no side it comes from.
constexpr Fixed kNoDirectionMeters = Fixed::from_raw(2072);
}  // namespace

// Starts the front build of an engineer: works out where it stands and sends it there.
// False (and the build is dropped) if there is nowhere to send it.
bool start_engineer_build(const EngineerOrderWorld& w, EntityId engineer, PendingBuild& build) {
    const auto* position = w.movement.components.get_component<Position>(engineer);
    if (!position) return false;
    // The direction from the engineer to the site; due +x if it is standing on it.
    const Fixed target_x = build.target.x, target_y = build.target.y;
    Fixed toward_x = target_x - position->x;
    Fixed toward_y = target_y - position->y;
    Fixed length = motion::length(toward_x, toward_y);
    if (length < kNoDirectionMeters) { toward_x = Fixed::one(); toward_y = Fixed::zero(); length = Fixed::one(); }
    // From the centre of a unit's build site; a structure's is worked out below.
    Fixed standoff = balance_rules().orders.unit_build_standoff;
    if (build.build_type >= 100) {
        // Stand just past the structure's clearance, on the side the engineer comes from.
        const StructureSiteRules rules = structure_site_rules(static_cast<uint8_t>(build.build_type - 100));
        const Fixed cell = w.movement.grids.ground.cell_extent();
        const Fixed clearance = cell + cell / Fixed::from_int(2);
        const Fixed half_x = rules.footprint_x / Fixed::from_int(2) + clearance;
        const Fixed half_y = rules.footprint_y / Fixed::from_int(2) + clearance;
        if (half_x > Fixed::zero() && half_y > Fixed::zero()) {
            // How far along that direction the clearance box is left: by its nearer face.
            Fixed edge = Fixed::max();
            const auto leaves_at = [&](Fixed half, Fixed toward) {
                if (toward != Fixed::zero())
                    edge = mow::sim::min(edge, mow::sim::mul_div(half, length.raw(), mow::sim::abs(toward).raw()));
            };
            leaves_at(half_x, toward_x);
            leaves_at(half_y, toward_y);
            // Beyond the structure's clearance edge.
            standoff = edge + balance_rules().orders.structure_build_standoff_margin;
        }
    }
    // `standoff` back from the site along that direction, multiplied before it is divided.
    build.approach = Position{target_x - mow::sim::mul_div(toward_x, standoff.raw(), length.raw()),
                              target_y - mow::sim::mul_div(toward_y, standoff.raw(), length.raw()), Fixed::zero()};
    movement::move_unit_with_route(w.movement, engineer, build.approach.x, build.approach.y,
                         build.approach.x + movement::tuning().minimum_formation_spacing, build.approach.y + movement::tuning().minimum_formation_spacing);
    build.started = true;
    return true;
}

// Whether a structure here would overlap one of these builds. `slack` shrinks the distance
// that counts as overlapping.
bool overlaps_builds(const Pathfinding& ground, const std::deque<PendingBuild>& waiting, uint8_t structure_type,
                     Fixed x, Fixed y, Fixed slack) {
    const Fixed two = Fixed::from_int(2);
    const StructureSiteRules rules = structure_site_rules(structure_type);
    // The same clearance a claimed site keeps (site_claimed).
    const Fixed margin = ground.cell_extent() - slack;
    for (const PendingBuild& build : waiting) {
        if (build.build_type < 100) continue;
        const StructureSiteRules other = structure_site_rules(static_cast<uint8_t>(build.build_type - 100));
        if (mow::sim::abs(x - build.target.x) < rules.footprint_x / two + other.footprint_x / two + margin &&
            mow::sim::abs(y - build.target.y) < rules.footprint_y / two + other.footprint_y / two + margin) {
            return true;
        }
    }
    return false;
}

// An ENGINEER_BUILD order as it runs. `command_step` is the finest distance a command's
// position can tell apart.
void order_engineer_build(const EngineerOrderWorld& w, EntityId engineer, uint16_t build_type, Fixed x, Fixed y,
                          bool queued, Fixed command_step) {
    // The order is judged again as it runs: a structure may not overlap one the engineer is
    // already waiting to build. The command carries the place rounded to its step, which may
    // bring a site that was accepted up to half a step closer, so a step is allowed for.
    if (build_type >= 100) {
        const auto* waiting = w.movement.components.get_component<EngineerBuilds>(engineer);
        if (waiting && overlaps_builds(w.movement.grids.ground, {waiting->list.begin(), waiting->list.end()},
                                       static_cast<uint8_t>(build_type - 100), x, y, command_step)) {
            log_message("VALIDATE_FAIL: build site overlaps a waiting build (entity=%u type=%u)\n", engineer, build_type);
            return;
        }
    }
    if (!w.movement.components.get_component<EngineerBuilds>(engineer))
        w.movement.components.add_component(engineer, EngineerBuilds{});
    auto& builds = w.movement.components.get_component<EngineerBuilds>(engineer)->list;
    if (!queued) builds.clear();
    PendingBuild build;
    build.build_type = build_type;
    build.target = Position{x, y, Fixed::zero()};
    const bool first = builds.empty();
    builds.push_back(build);
    if (first && !start_engineer_build(w, engineer, builds.front())) builds.erase(builds.begin());
    if (builds.empty()) w.movement.components.remove_component<EngineerBuilds>(engineer);
}

// An engineer given a move, stop, attack or similar order gives up its builds.
void drop_builds_on_new_order(ComponentManager& components, const InputCommand& cmd) {
    switch (static_cast<CommandType>(cmd.cmd_type)) {
        case CommandType::MOVE: case CommandType::STOP: case CommandType::ATTACK: case CommandType::PATROL:
        case CommandType::DEFEND: case CommandType::HARVEST: case CommandType::RETURN: case CommandType::INSTALL:
            components.remove_component<EngineerBuilds>(static_cast<EntityId>(cmd.entity_id));
            break;
        default: break;
    }
}

}  // namespace rts::construction
