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

TEST(simulation_runs_with_no_network_attached_and_detaches_cleanly) {
    Simulation simulation;
    check(simulation.network_port() == nullptr && !simulation.is_multiplayer_session(), "a new simulation is a local match");
    {
        NetworkPort* observed = nullptr;
        struct Probe final : NetworkPort {
            NetworkPort** seen;
            bool destroyed = false;
            bool is_connected() const override { return false; }
            bool is_multiplayer_session() const override { return false; }
            void send_command(const InputCommand&) override {}
            bool receive_command(InputCommand&) override { return false; }
            void receive_packets() override { ++packets; }
            void update(float) override { ++updates; }
            void reset() override {}
            void simulation_destroyed() override { destroyed = true; }
            int packets = 0, updates = 0;
        } probe;
        probe.seen = &observed;
        {
            Simulation attached;
            attached.set_network_port(&probe);
            attached.start();
            attached.step();
            attached.step();
        }
        check(probe.packets == 2 && probe.updates == 2, "the port is pumped once per tick");
        check(probe.destroyed, "the port is told when the simulation goes away");
    }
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
