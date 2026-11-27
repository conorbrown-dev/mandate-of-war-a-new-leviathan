// The ticks on which control points change hands and battles end. The numbers are what the
// floating-point rules gave; the user chose to keep them (a single unit takes 101 ticks, not 100).

#include <algorithm>
#include <bit>
#include <cstdint>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <vector>

#include "simulation/control_point_battle.hpp"
#include "test_framework.hpp"

using namespace rts;

namespace {

void verify(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

// ---- How these tests talk to the battle ----------------------------------------------------
constexpr float kRadius = 20.0f;
bool start(ControlPointBattle& battle, std::uint32_t hold_ticks) {
    return battle.begin({ControlPointDefinition{to_fixed(0.0f), to_fixed(0.0f), to_fixed(kRadius)}},
                        FactionId::ELITE_PRECISION, FactionId::MASS_WARFARE, hold_ticks);
}
ControlPointUnitPresence unit_at(FactionId faction, float x, float y) { return {faction, to_fixed(x), to_fixed(y)}; }
// Whether the point's capture is exactly the single `expected`.
bool capture_is(const ControlPointSnapshot& point, float expected) {
    return point.capture.bits() == (expected == 0.0f ? 0u : std::bit_cast<std::uint32_t>(expected));
}
// ---------------------------------------------------------------------------------------------

std::vector<ControlPointUnitPresence> crowd(unsigned friendly, unsigned enemy) {
    std::vector<ControlPointUnitPresence> units;
    for (unsigned i = 0; i < friendly; ++i) units.push_back(unit_at(FactionId::ELITE_PRECISION, 1.0f, 1.0f));
    for (unsigned i = 0; i < enemy; ++i) units.push_back(unit_at(FactionId::MASS_WARFARE, -1.0f, 1.0f));
    return units;
}

struct Phase {
    unsigned friendly, enemy;
    int ticks;
};

const ControlPointSnapshot& run(ControlPointBattle& battle, std::initializer_list<Phase> phases) {
    for (const Phase& phase : phases) {
        const auto units = crowd(phase.friendly, phase.enemy);
        for (int tick = 0; tick < phase.ticks; ++tick) battle.update(units);
    }
    return battle.points().front();
}

// How many ticks of these units until the point first reads `wanted`.
int ticks_until(ControlPointBattle& battle, unsigned friendly, unsigned enemy, ControlPointState wanted) {
    const auto units = crowd(friendly, enemy);
    for (int tick = 1; tick <= 1000; ++tick) {
        battle.update(units);
        if (battle.points().front().state == wanted) return tick;
    }
    return -1;
}

// The rules as the floating-point code had them, for one point.
struct OldPoint {
    float progress = 0.0f;
    ControlPointState state = ControlPointState::NEUTRAL;
    void update(unsigned friendly, unsigned enemy) {
        const float delta = 0.20f * (50.0f / 1000.0f);
        if (friendly > 0 && enemy > 0) {
            state = ControlPointState::CONTESTED;
        } else if (friendly > 0) {
            progress = std::min(1.0f, progress + delta * friendly);
            state = progress >= 1.0f ? ControlPointState::FRIENDLY : ControlPointState::CONTESTED;
        } else if (enemy > 0) {
            progress = std::max(-1.0f, progress - delta * enemy);
            state = progress <= -1.0f ? ControlPointState::ENEMY : ControlPointState::CONTESTED;
        } else if (progress < 0.0001f && progress > -0.0001f) {
            progress = 0.0f;
            state = ControlPointState::NEUTRAL;
        } else {
            state = progress > 0.0f ? ControlPointState::FRIENDLY : ControlPointState::ENEMY;
        }
    }
};

}  // namespace

TEST(one_to_twelve_units_take_a_control_point_on_the_old_ticks) {
    const int expected[] = {101, 51, 34, 25, 20, 17, 15, 13, 12, 10, 10, 9};
    for (unsigned units = 1; units <= 12; ++units) {
        ControlPointBattle ours, theirs;
        verify(start(ours, 100000) && start(theirs, 100000), "begun");
        const int friendly = ticks_until(ours, units, 0, ControlPointState::FRIENDLY);
        const int enemy = ticks_until(theirs, 0, units, ControlPointState::ENEMY);
        verify(friendly == expected[units - 1] && enemy == expected[units - 1],
               std::to_string(units) + " units: " + std::to_string(friendly) + " and " + std::to_string(enemy));
    }
}

TEST(changing_numbers_and_sides_take_a_control_point_on_the_old_ticks) {
    struct Case {
        const char* name;
        std::initializer_list<Phase> before;
        unsigned friendly, enemy;
        ControlPointState wanted;
        int ticks;
    };
    const Case cases[] = {
        {"one for 50 ticks, then two", {{1, 0, 50}}, 2, 0, ControlPointState::FRIENDLY, 26},
        {"three for 10 ticks, then one", {{3, 0, 10}}, 1, 0, ControlPointState::FRIENDLY, 71},
        {"taken by two, retaken by three", {{2, 0, 51}}, 0, 3, ControlPointState::ENEMY, 67},
        {"taken by two, retaken by one", {{2, 0, 51}}, 0, 1, ControlPointState::ENEMY, 201},
        {"part taken, then turned by two", {{1, 0, 37}}, 0, 2, ControlPointState::ENEMY, 69},
        {"seven, then four against, then one", {{7, 0, 3}, {0, 4, 9}}, 1, 0, ControlPointState::FRIENDLY, 116},
        {"a fight and an empty spell change nothing", {{1, 0, 30}, {1, 1, 100}, {0, 0, 100}}, 1, 0, ControlPointState::FRIENDLY, 71},
    };
    for (const Case& c : cases) {
        ControlPointBattle battle;
        verify(start(battle, 100000), "begun");
        run(battle, c.before);
        const int ticks = ticks_until(battle, c.friendly, c.enemy, c.wanted);
        verify(ticks == c.ticks, std::string(c.name) + ": " + std::to_string(ticks) + " ticks");
    }
}

TEST(an_empty_control_point_keeps_its_progress_unless_it_is_next_to_nothing) {
    const auto left_alone = [](std::initializer_list<Phase> phases) {
        ControlPointBattle battle;
        verify(start(battle, 100000), "begun");
        run(battle, phases);
        return run(battle, {{0, 0, 1}});
    };
    const ControlPointSnapshot even = left_alone({{1, 0, 40}, {0, 1, 40}});
    verify(even.state == ControlPointState::NEUTRAL && capture_is(even, 0.0f), "as much undone as done is neutral");
    // 33 steps of one do not quite undo 11 steps of three; the speck left over counts as nothing.
    const ControlPointSnapshot speck = left_alone({{3, 0, 11}, {0, 1, 33}});
    verify(speck.state == ControlPointState::NEUTRAL && capture_is(speck, 0.0f), "a speck is neutral");
    // A hundred ticks of one unit is a hair short of the whole point, which then reads as held.
    const ControlPointSnapshot nearly = left_alone({{1, 0, 100}});
    verify(nearly.state == ControlPointState::FRIENDLY && !capture_is(nearly, 1.0f), "nearly taken, left alone, is friendly");
    const ControlPointSnapshot slight = left_alone({{1, 0, 60}, {0, 1, 59}});
    verify(slight.state == ControlPointState::FRIENDLY, "one step's worth is not nothing");
}

TEST(control_point_capture_matches_the_old_rules_tick_for_tick) {
    std::uint32_t draw = 91;
    const auto next = [&draw](std::uint32_t bound) {
        draw = draw * 1664525u + 1013904223u;
        return (draw >> 8) % bound;
    };
    for (int round = 0; round < 300; ++round) {
        ControlPointBattle battle;
        verify(start(battle, 100000000), "begun");
        OldPoint old;
        for (int phase = 0; phase < 40; ++phase) {
            const std::uint32_t kind = next(8);
            const unsigned most = round % 3 == 0 ? 60u : 6u;
            const unsigned friendly = kind <= 3 ? 1 + next(most) : (kind == 4 ? 1 + next(most) : 0);
            const unsigned enemy = kind >= 4 && kind <= 6 ? 1 + next(most) : 0;
            const int ticks = 1 + static_cast<int>(next(kind == 7 ? 5 : 60));
            const auto units = crowd(friendly, enemy);
            for (int tick = 0; tick < ticks; ++tick) {
                battle.update(units);
                old.update(friendly, enemy);
                const ControlPointSnapshot& point = battle.points().front();
                verify(point.state == old.state && capture_is(point, old.progress),
                       "round " + std::to_string(round) + ", phase " + std::to_string(phase) + ", tick " + std::to_string(tick));
            }
        }
    }
}

// What views are given never says a point is wholly taken before it is, nor loses the sign.
TEST(a_control_points_shown_progress_stops_short_of_the_ends_until_it_reaches_them) {
    const mow::sim::Fixed short_of_one = mow::sim::Fixed::from_raw(mow::sim::Fixed::kOneRaw - 1);
    for (const bool enemy : {false, true}) {
        ControlPointBattle battle;
        verify(start(battle, 100000), "begun");
        // 100 ticks of one unit is 0.99999934, which the nearest 1/65536 would call 1.
        const ControlPointSnapshot& point = run(battle, {{enemy ? 0u : 1u, enemy ? 1u : 0u, 100}});
        verify(point.capture_progress() == (enemy ? -short_of_one : short_of_one), "held short of the end");
        run(battle, {{enemy ? 0u : 1u, enemy ? 1u : 0u, 1}});
        verify(point.capture_progress() == (enemy ? -mow::sim::Fixed::one() : mow::sim::Fixed::one()), "then the end");
    }
}

TEST(a_control_point_battle_is_won_and_lost_on_the_old_ticks) {
    ControlPointBattle won;
    verify(start(won, 4), "begun");
    run(won, {{1, 0, 103}});
    verify(won.result() == ControlPointBattleResult::ACTIVE, "not yet");
    run(won, {{1, 0, 1}});
    verify(won.result() == ControlPointBattleResult::VICTORY, "101 ticks to take the point, 3 more to have held it for 4");

    ControlPointBattle lost;
    verify(start(lost, 40), "begun");
    run(lost, {{2, 0, 60}});   // taken on tick 51 and held for 10
    verify(lost.hold_elapsed_ticks() == 10, "held for ten ticks");
    run(lost, {{0, 2, 100}});  // the enemy needs 101 ticks from full to turn it
    verify(lost.hold_elapsed_ticks() == 0 && lost.result() == ControlPointBattleResult::ACTIVE, "the hold is lost while it turns");
    run(lost, {{0, 2, 1}});
    verify(lost.points().front().state == ControlPointState::ENEMY && lost.hold_elapsed_ticks() == -1, "turned");
    run(lost, {{0, 2, 38}});
    verify(lost.result() == ControlPointBattleResult::ACTIVE, "not yet");
    run(lost, {{0, 2, 1}});
    verify(lost.result() == ControlPointBattleResult::DEFEAT, "held against the player as long as it takes to win");
}
