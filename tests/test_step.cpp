#include <stdexcept>

#include "simulation/simulation.hpp"
#include "test_framework.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

}  // namespace

TEST(step_does_nothing_unless_the_simulation_is_running) {
    Simulation simulation;
    simulation.step();
    check(simulation.simulation_tick() == 0, "step before start does not advance");
    simulation.start();
    simulation.step();
    check(simulation.simulation_tick() == 1, "step after start advances");
    simulation.stop();
    simulation.step();
    check(simulation.simulation_tick() == 1, "step after stop does not advance");
}

TEST(tick_observer_runs_once_per_tick_whoever_drives_it_and_can_be_cleared) {
    Simulation simulation;
    simulation.start();
    int calls = 0;
    uint32_t last_tick = 0;
    simulation.set_tick_observer([&](Simulation& observed) { ++calls; last_tick = observed.simulation_tick(); });
    for (int tick = 0; tick < 3; ++tick) simulation.step();
    check(calls == 3 && last_tick == 3, "the observer runs after each tick with the clock already advanced");
    simulation.stop();
    simulation.step();
    check(calls == 3, "a tick that does not run is not observed");
    simulation.start();
    simulation.set_tick_observer(nullptr);
    simulation.step();
    check(calls == 3, "a cleared observer is not called");
}
