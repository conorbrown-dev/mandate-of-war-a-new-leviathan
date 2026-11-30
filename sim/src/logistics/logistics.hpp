#pragma once
// The logistics module: its rules' headers, and its section of a save. The rules are functions
// (facility_lookup, safe_return, flight_deck_orders, intelligence_records, and the systems); what
// they remember is LogisticsState and the components.

#include <cstdint>

#include "ecs/component_manager.hpp"
#include "logistics/facility_lookup.hpp"
#include "logistics/flight_deck_orders.hpp"
#include "logistics/intelligence_records.hpp"
#include "logistics/logistics_state.hpp"
#include "logistics/logistics_world.hpp"
#include "logistics/safe_return.hpp"
#include "mow/sim/ticks.hpp"
#include "pathfinding/pathfinding.hpp"
#include "simulation/legacy_float.hpp"
#include "simulation/number_types.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/naval_vessel.hpp"
#include "ecs/components/airbase.hpp"
#include "ecs/components/carrier.hpp"
#include "ecs/components/intelligence.hpp"
#include "ecs/components/recovery_facility.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

// A count of ticks as the single-precision milliseconds the airborne-time sums are made in.
inline legacy::Single single_ms_of_ticks(std::uint32_t ticks) {
    return legacy::Single::from_int(ticks) * legacy::Single::from_int(mow::sim::kTickMilliseconds);
}

// Every field of logistics that can change what happens next, in a fixed order, for the
// full-state hash and save files (simulation/manager_state.cpp). The flight decks and the ways home
// are components: they are written from `components` (none when it is null), and read into
// `tables`, which place_logistics_tables() gives back once the components have been read.
void write_logistics(mow::sim::ByteWriter& out, const LogisticsState& state, const ComponentManager* components);
// False (state unspecified, the caller discards it) when the buffer is short or names something
// that cannot exist.
bool read_logistics(mow::sim::ByteReader& in, LogisticsState& state, LogisticsTables& tables);
void place_logistics_tables(ComponentManager& components, LogisticsTables&& tables);

}  // namespace rts
