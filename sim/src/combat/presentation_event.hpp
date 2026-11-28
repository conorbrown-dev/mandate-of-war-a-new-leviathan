#pragma once
#include <cstdint>
#include <array>
#include <functional>
#include "simulation/number_types.hpp"
#include "ecs/entity.hpp"

namespace rts {
enum class CombatEventKind : uint8_t { SHOT, HIT, DESTROYED };
// The two numbers are a shot's velocity in metres a second; zero for the other kinds.
using CombatEventSink = std::function<void(CombatEventKind, EntityId, Fixed, Fixed)>;

// Transient presentation evidence, never part of replay/hash/gameplay state.
struct CombatPresentationEvent {
    uint64_t sequence;
    uint32_t tick;
    CombatEventKind kind;
    EntityId entity;
    int unit_type;
    int faction;
    Fixed x, y, velocity_x, velocity_y;
    bool airborne;
    uint8_t audience;
    std::array<uint64_t, 3> viewer_sequences{};
};
}
