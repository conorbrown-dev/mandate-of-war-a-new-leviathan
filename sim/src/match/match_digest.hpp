#pragma once
// The match: what its record samples, the older partial state hash and each side's figures.
#include <cstdint>

#include "ecs/component_manager.hpp"
#include "ecs/entity.hpp"
#include "production/production_manager.hpp"
#include "simulation/match_record.hpp"
#include "simulation/power_grid.hpp"
#include "simulation/world_state.hpp"

namespace rts::matchflow {

struct MatchDigestView {
    const EntityManager& entities;
    const ComponentManager& components;
    const ProductionManager& production;
    const PowerGrid& power;
    const MatchState& match;
    uint32_t tick;
};

// A hash of everything that decides the match (Simulation::state_hash).
uint64_t match_state_hash(const MatchDigestView& w);
MatchSample sample_factions(const MatchDigestView& w);

}  // namespace rts::matchflow
