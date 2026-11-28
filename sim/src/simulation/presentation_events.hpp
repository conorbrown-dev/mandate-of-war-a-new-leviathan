#pragma once
// What the view is told about a match: combat events and command-network radio calls. They are
// written by the rules and read by no rule; they are not saved or hashed.

#include <cstddef>
#include <cstdint>
#include <vector>

#include "fog_of_war/sight.hpp"
#include "simulation/world_state.hpp"

namespace rts::presentation {

inline constexpr std::size_t kMaxCombatEvents = 2048;
inline constexpr std::size_t kMaxRadioEvents = 64;

// What recording a combat event reads and writes: who saw it decides who is told.
struct CombatEventWorld {
    PresentationEvents& events;
    fog::SightView view;
    uint32_t tick;
};

// What a radio call reads and writes. Its reference point is the listener's command post.
struct RadioEventWorld {
    PresentationEvents& events;
    const ComponentManager& components;
    const MatchState& match;
    uint32_t tick;
};

void record_combat_event(const CombatEventWorld& w, CombatEventKind kind, EntityId entity, Fixed vx = Fixed(),
                         Fixed vy = Fixed());
std::vector<CombatPresentationEvent> combat_events_after(const PresentationEvents& events, uint64_t cursor, FactionId viewer);
void record_radio_event(const RadioEventWorld& w, RadioEventKind kind, FactionId listener, Fixed x, Fixed y,
                        int count = 1, EntityId subject = INVALID_ENTITY);
std::vector<RadioEvent> radio_events_after(const PresentationEvents& events, uint64_t cursor, FactionId listener);

}  // namespace rts::presentation
