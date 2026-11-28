#pragma once
#include <cstdint>
#include <array>
#include "simulation/number_types.hpp"
#include "ecs/entity.hpp"

namespace rts {
enum class CombatEventKind : uint8_t { SHOT, HIT, DESTROYED };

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
