#pragma once
// The match: system "match_result". A side loses with its command post; with a key-site rule, one
// that holds enough sites long enough wins.
#include "ecs/component_manager.hpp"
#include "production/production_manager.hpp"
#include "simulation/world_state.hpp"

namespace rts::matchflow {

struct MatchResultWorld {
    MatchState& match;
    const ComponentManager& components;
    const ProductionManager& production;
    const SiteState& sites;
    const FuelState& fuel;
};

void match_result_system(const MatchResultWorld& w);

}  // namespace rts::matchflow
