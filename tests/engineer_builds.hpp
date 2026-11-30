#pragma once
// What an engineer is still to build, for tests: its list, which must exist.
#include <stdexcept>
#include <vector>

#include "simulation/simulation.hpp"
#include "support/simulation_test_access.hpp"

inline const std::vector<rts::PendingBuild>& waiting_of(rts::Simulation& simulation, rts::EntityId engineer) {
    const auto* builds = test_access(simulation).component_manager().get_component<rts::EngineerBuilds>(engineer);
    if (!builds) throw std::runtime_error("the engineer has no list of builds");
    return builds->list;
}
