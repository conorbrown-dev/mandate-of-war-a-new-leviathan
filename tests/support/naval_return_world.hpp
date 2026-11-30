#pragma once
// The shipped Broken Strait world with two patrol boats for each of two sides, for the tests of
// what asking about a ship's RETURN order does: one boat lies at a naval base (the order is
// accepted) and one far out of any base's reach (it is refused). Set up before the first tick.

#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "content/file_host_io.hpp"
#include "content/scenario_loader.hpp"
#include "simulation/simulation.hpp"
#include "simulation/world_setup.hpp"

namespace rts::test {

struct ReturnShips {
    EntityId at_base[2] = {INVALID_ENTITY, INVALID_ENTITY};
    EntityId far_out[2] = {INVALID_ENTITY, INVALID_ENTITY};
};

// Adds the boats and their bases to a world already built and not yet run.
inline ReturnShips add_return_ships(Simulation& simulation) {
    const auto need = [](bool ok, const char* what) {
        if (!ok) throw std::runtime_error(std::string("naval return world: ") + what);
    };
    WorldSetup setup(simulation);
    // Water cells, in row order, each more than `apart` metres from every one already taken.
    const Pathfinding& sea = simulation.naval_pathfinding();
    std::vector<std::pair<Fixed, Fixed>> water;
    const Fixed apart = Fixed::from_int(1500);
    for (int row = 0; row < 320 && water.size() < 4; row += 4) {
        for (int column = 0; column < 320 && water.size() < 4; column += 4) {
            if (!sea.is_walkable(column, row)) continue;
            const Fixed x = sea.to_world_x(column), y = sea.to_world_y(row);
            bool clear = true;
            for (const auto& [taken_x, taken_y] : water) {
                clear = clear && (mow::sim::abs(x - taken_x) > apart || mow::sim::abs(y - taken_y) > apart);
            }
            if (clear) water.emplace_back(x, y);
        }
    }
    need(water.size() == 4, "four places at sea, far apart");

    ReturnShips ships;
    for (int side = 0; side < 2; ++side) {
        const auto faction = static_cast<FactionId>(simulation.world_summary().faction[side]);
        const auto [x, y] = water[static_cast<std::size_t>(side) * 2];
        const auto [out_x, out_y] = water[static_cast<std::size_t>(side) * 2 + 1];
        // The side's own base, its quay out at the place at sea.
        const EntityId post = simulation.world_summary().base[side];
        need(simulation.component_manager().get_component<RecoveryFacility>(post) == nullptr, "a post that is no facility yet");
        need(setup.add_naval_base(post, x, y, Fixed::from_int(300)), "a naval base");
        const int near = setup.create_unit(x, y, UnitType::ELITE_PATROL_BOAT, faction);
        const int far = setup.create_unit(out_x, out_y, UnitType::ELITE_PATROL_BOAT, faction);
        need(near >= 0 && far >= 0, "two boats");
        ships.at_base[side] = static_cast<EntityId>(near);
        ships.far_out[side] = static_cast<EntityId>(far);
    }
    return ships;
}

inline ReturnShips build_return_world(Simulation& simulation) {
    content::install_file_host_io();
    ScenarioDefinition definition;
    if (!content::load_scenario("data/scenarios/broken_strait/scenario.json", definition).empty())
        throw std::runtime_error("naval return world: the scenario does not load");
    definition.layout.present = false;
    if (!simulation.build_world(definition).empty()) throw std::runtime_error("naval return world: the world does not build");
    WorldSetup(simulation).disable_ai();
    return add_return_ships(simulation);
}

}  // namespace rts::test
