// The frame clock (src/bridge/frame_clock.hpp): real time in, whole ticks out.
// These are the pacing rules the simulation used to carry itself; the tests moved with them.

#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

#include "bridge/frame_clock.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;
using rts::bridge::FrameClock;

namespace {

void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

void build_battle(Simulation& simulation) {
    simulation.start();
    test_access(simulation).enable_ai(false);
    std::vector<EntityId> elite, mass;
    for (int i = 0; i < 6; ++i) {
        elite.push_back(static_cast<EntityId>(test_access(simulation).create_unit_with_type(
            fx(-40.0f + 4.0f * i), fx(0.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION)));
        mass.push_back(static_cast<EntityId>(test_access(simulation).create_unit_with_type(
            fx(40.0f - 4.0f * i), fx(0.0f), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE)));
    }
    simulation.issue_commands(elite, FactionId::ELITE_PRECISION, CommandType::MOVE, fx(0), fx(0));
    simulation.issue_commands(mass, FactionId::MASS_WARFARE, CommandType::MOVE, fx(0), fx(0));
}

}  // namespace

TEST(frame_clock_at_one_tick_per_frame_is_the_same_match_as_calling_step) {
    Simulation by_clock, by_step;
    build_battle(by_clock);
    build_battle(by_step);
    FrameClock clock(by_clock);
    for (int tick = 1; tick <= 300; ++tick) {
        check(clock.advance(0.05) == 1, "a 50 ms frame at normal speed is one tick");
        by_step.step();
        check(by_clock.simulation_tick() == static_cast<uint32_t>(tick), "one tick per frame");
        check(by_clock.state_hash() == by_step.state_hash(), "the clock changes nothing about a tick");
    }
}

TEST(frame_clock_turns_a_steady_frame_rate_into_twenty_ticks_a_second) {
    Simulation simulation;
    simulation.start();
    FrameClock clock(simulation);
    int ticks = 0;
    for (int frame = 0; frame < 64; ++frame) ticks += clock.advance(1.0 / 64.0);   // 15.625 ms: exact in binary
    check(ticks == 20 && simulation.simulation_tick() == 20, "64 frames of 1/64 s is one second is 20 ticks");
    check(clock.fraction() == 0.0, "nothing is left over");
    for (int frame = 0; frame < 128; ++frame) ticks += clock.advance(1.0 / 128.0);   // 7.8125 ms
    check(ticks == 40, "a faster frame rate gives the same tick rate");
}

TEST(frame_clock_keeps_the_fraction_of_a_tick_for_the_next_frame) {
    Simulation simulation;
    simulation.start();
    FrameClock clock(simulation);
    check(clock.advance(0.025) == 0 && clock.fraction() == 0.5, "half a tick: no tick yet, the clock is halfway");
    check(clock.advance(0.025) == 1 && clock.fraction() == 0.0, "the other half completes it");
    check(clock.advance(0.0375) == 0 && clock.fraction() == 0.75, "three quarters");
    check(clock.advance(0.0375) == 1 && clock.fraction() == 0.5, "and a half over");
    check(simulation.simulation_tick() == 2, "two ticks ran");
}

TEST(frame_clock_ignores_a_time_that_is_not_a_positive_number_and_a_match_that_is_not_running) {
    Simulation simulation;
    FrameClock clock(simulation);
    check(clock.advance(1.0) == 0 && simulation.simulation_tick() == 0, "nothing runs before start");
    simulation.start();
    for (const double bad : {0.0, -1.0, std::numeric_limits<double>::infinity(),
                             -std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
        check(clock.advance(bad) == 0, "a bad time runs no tick");
    }
    check(clock.fraction() == 0.0 && simulation.simulation_tick() == 0, "and leaves no residue in the clock");
    simulation.stop();
    check(clock.advance(1.0) == 0 && simulation.simulation_tick() == 0, "nothing runs after stop");
}

TEST(frame_clock_bounds_a_stalled_frame_and_caps_ticks_per_frame) {
    Simulation simulation;
    simulation.start();
    FrameClock clock(simulation);
    check(clock.advance(30.0) == 5 && clock.fraction() == 0.0, "a 30 second stall buys no more than a quarter second");
    check(clock.dropped_ticks() == 0, "the stall clamp is not a dropped tick: that time never counted");

    // A cap lower than the clamp: the clock runs the cap, drops the rest whole, keeps the fraction.
    Simulation capped_simulation;
    capped_simulation.start();
    FrameClock capped(capped_simulation, 3);
    check(capped.advance(0.2375) == 3, "4.75 ticks of time, but the cap is three");
    check(capped.dropped_ticks() == 1 && std::abs(capped.fraction() - 0.75) < 1e-9,
          "the fourth tick is dropped, not queued; the three quarters remain");
    check(capped.advance(0.0125) == 1, "the remaining fraction still completes a tick later");
    check(capped_simulation.simulation_tick() == 4, "so 3 then 1");
}

TEST(frame_clock_speed_scales_real_time_without_changing_what_a_tick_does) {
    for (const double speed : {0.25, 0.5, 0.75, 1.0, 1.25, 1.5, 1.75}) {
        Simulation actual, reference;
        build_battle(actual);
        build_battle(reference);
        FrameClock clock(actual);
        check(clock.set_speed(speed), "single-player accepts every speed step");
        for (int frame = 0; frame < 100; ++frame) clock.advance(0.010);
        const int ticks = static_cast<int>(20 * speed);
        for (int tick = 0; tick < ticks; ++tick) reference.step();
        check(actual.simulation_tick() == static_cast<uint32_t>(ticks), "a second of wall time is 20 * speed ticks");
        check(actual.state_hash() == reference.state_hash(), "a faster or slower clock gives identical fixed-tick state");

        clock.reset();
        check(clock.speed() == 1.0, "a new match always starts at 100 percent");
        Simulation again;
        again.start();
        FrameClock long_frames(again);
        long_frames.set_speed(speed);
        for (int frame = 0; frame < 4; ++frame) long_frames.advance(0.250);
        check(again.simulation_tick() == static_cast<uint32_t>(ticks),
              "long frames lose no fractional tick at any speed");
    }
}

namespace {
// A network match as the clock sees it: it may hold a tick back.
struct Gate final : rts::bridge::TickGate {
    Simulation& simulation;
    bool open = true;
    int asked = 0;
    explicit Gate(Simulation& s) : simulation(s) {}
    bool run_tick() override {
        ++asked;
        if (open) simulation.step();
        return open;
    }
};
}  // namespace

TEST(frame_clock_refuses_invalid_speeds_and_locks_a_gated_match_to_normal) {
    Simulation simulation;
    simulation.start();
    test_access(simulation).enable_ai(false);
    FrameClock clock(simulation);
    check(clock.set_speed(0.75), "a valid speed is accepted");
    for (const double invalid : {0.0, -1.0, 0.24, 1.76, std::numeric_limits<double>::infinity(),
                                 std::numeric_limits<double>::quiet_NaN()}) {
        check(!clock.set_speed(invalid), "an invalid speed is refused");
        check(clock.speed() == 0.75, "and leaves the current pacing intact");
    }
    check(clock.set_speed(1.75), "an offline game can speed up");
    Gate gate(simulation);
    clock.set_gate(&gate);
    check(clock.speed_locked() && clock.speed() == 1.0, "a network match locks the speed to normal at once");
    check(!clock.set_speed(0.25) && !clock.set_speed(1.75), "and no speed can be set during it");
    for (int frame = 0; frame < 4; ++frame) clock.advance(0.250);
    check(simulation.simulation_tick() == 20 && gate.asked == 20, "every tick is asked of the gate, at normal speed");
    clock.set_gate(nullptr);
    check(clock.speed() == 1.0 && !clock.speed_locked(), "leaving does not restore an old fast speed");
}

TEST(frame_clock_runs_no_tick_a_gate_holds_back_and_does_not_burst_afterwards) {
    Simulation simulation;
    simulation.start();
    test_access(simulation).enable_ai(false);
    FrameClock clock(simulation);
    Gate gate(simulation);
    clock.set_gate(&gate);
    gate.open = false;
    for (int frame = 0; frame < 100; ++frame) check(clock.advance(0.05) == 0, "nothing runs while the gate is shut");
    check(simulation.simulation_tick() == 0, "and the clock never steps the simulation itself");
    check(clock.fraction() < 1.0, "the presented fraction stays below a whole tick");
    gate.open = true;
    const int after = clock.advance(0.001);
    check(after == FrameClock::kMaxOwedTicksWhileWaiting, "five seconds of waiting leave two ticks owed, not a hundred");
    check(clock.advance(0.05) == 1, "and then one tick a frame again");
}

TEST(frame_clock_times_ticks_for_the_profiler) {
    Simulation simulation;
    simulation.start();
    FrameClock clock(simulation);
    check(clock.last_tick_ms() == 0.0, "no tick has run yet");
    clock.advance(0.05);
    check(clock.last_tick_ms() > 0.0 && clock.last_tick_ms() < 1000.0, "a tick takes a measurable, sane time");
}
