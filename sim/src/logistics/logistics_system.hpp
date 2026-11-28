#pragma once
// Logistics: system "logistics". One tick of aircraft endurance, the flight decks (runway
// operations and the servicing of what has landed), ships' endurance and the fading of contacts out
// of sight.

#include "ecs/component_manager.hpp"
#include "logistics/logistics_state.hpp"

namespace rts::air {

struct LogisticsSystemWorld {
    ComponentManager& components;
    LogisticsState& state;
};

// The four passes, in this order: it decides, for one, that an aircraft which runs dry on the tick
// it would have landed is lost.
void logistics_system(const LogisticsSystemWorld& w);

// One tick of one aircraft's or one ship's endurance, and of every flight deck.
void aircraft_endurance(const LogisticsSystemWorld& w, EntityId aircraft_id);
void naval_endurance(const LogisticsSystemWorld& w, EntityId vessel_id);
void flight_decks(const LogisticsSystemWorld& w);
void fade_contacts(const LogisticsSystemWorld& w);

}  // namespace rts::air
