#include <stdexcept>

#include "simulation/simulation.hpp"
#include "test_framework.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

void build_battle(Simulation& simulation, std::vector<EntityId>& a, std::vector<EntityId>& b) {
    simulation.start();
    simulation.enable_ai(false);
    for (int i = 0; i < 6; ++i) {
        a.push_back(static_cast<EntityId>(simulation.create_unit_with_type(-40.0f + 4.0f * i, 0.0f, UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION)));
        b.push_back(static_cast<EntityId>(simulation.create_unit_with_type(40.0f - 4.0f * i, 0.0f, UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE)));
    }
    simulation.issue_commands(a, FactionId::ELITE_PRECISION, CommandType::MOVE, 0, 0);
    simulation.issue_commands(b, FactionId::MASS_WARFARE, CommandType::MOVE, 0, 0);
}
}  // namespace

TEST(step_advances_exactly_one_tick_and_matches_update) {
    Simulation by_update, by_step;
    std::vector<EntityId> ua, ub, sa, sb;
    build_battle(by_update, ua, ub);
    build_battle(by_step, sa, sb);
    check(by_step.simulation_tick() == 0, "a fresh match starts at tick zero");
    for (int tick = 1; tick <= 300; ++tick) {
        by_update.update(50.0f);
        by_step.step();
        check(by_step.simulation_tick() == static_cast<uint32_t>(tick), "step advances exactly one tick");
        const auto x = by_update.get_state(), y = by_step.get_state();
        check(x.entity_ids == y.entity_ids && x.positions_x == y.positions_x && x.positions_y == y.positions_y &&
              x.health_current == y.health_current, "step and update(50) produce identical state every tick");
    }
}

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

TEST(tick_observer_runs_once_per_update_tick_and_can_be_cleared) {
    Simulation simulation;
    simulation.start();
    int calls = 0;
    uint32_t last_tick = 0;
    simulation.set_tick_observer([&](Simulation& observed) { ++calls; last_tick = observed.simulation_tick(); });
    simulation.update(150.0f);  // three 50 ms ticks
    check(calls == 3 && last_tick == 3, "the observer runs after each tick with the clock already advanced");
    simulation.step();
    check(calls == 3, "step() alone does not call the observer; only the frame driver does");
    simulation.set_tick_observer(nullptr);
    simulation.update(100.0f);
    check(calls == 3, "a cleared observer is not called");
}
