#pragma once

// When forces arriving by transport launch and are due.
//
// Each estimate is a few single-precision sums, one of them often a distance over a speed, rounded
// up to a whole tick. Single precision rounds them to a different tick from the exact figure for
// many lengths (827 of the 11,367 rail orders in tests/test_transport_timing.cpp), and the user
// chose to keep every tick, so the sums are done in legacy::Single.

#include <cstdint>

#include "data/balance_rules.hpp"
#include "mow/sim/fixed.hpp"
#include "mow/sim/ticks.hpp"
#include "simulation/legacy_single.hpp"

namespace rts::transport {

// The airlift's flight, the time under canopy and the spacing of departures are
// data/balance.json's (transport), in whole seconds.
// How long a paratrooper is under canopy, in ticks.
inline std::uint32_t parachute_ticks() {
    return static_cast<std::uint32_t>(balance_rules().transport.parachute_seconds) * mow::sim::kTicksPerSecond;
}

// A build time arrives as the data's seconds in single precision (UnitPrototype). A speed arrives
// as the unit's Fixed, which for every shipped ship and aircraft is the data's figure exactly
// (tests/test_unit_numbers.cpp).
inline legacy::Single single_whole(std::int64_t value) { return legacy::Single::from_int(value); }

// A position as single precision holds it: to 24 bits, then to the nearest 1/65536.
inline mow::sim::Fixed single_rounded(mow::sim::Fixed value) { return legacy::Single::from_fixed(value).to_fixed(); }

// A speed that is at least a metre a second.
inline legacy::Single speed_at_least_one(legacy::Single speed) {
    const legacy::Single one = single_whole(1);
    return speed < one ? one : speed;
}

// The first whole tick at or after this many seconds from now; none for nothing or less.
inline std::uint32_t ticks_for(legacy::Single seconds) {
    const std::int64_t ticks = (seconds * single_whole(mow::sim::kTicksPerSecond)).ceil_int();
    if (ticks <= 0) return 0;
    return ticks >= 0xFFFFFFFFll ? 0xFFFFFFFFu : static_cast<std::uint32_t>(ticks);
}

// How long after the order a force leaves, and is due, in ticks.
struct Schedule {
    std::uint32_t launch = 0;
    std::uint32_t arrive = 0;
};

// Built, then flown in.
inline std::uint32_t airlift_ticks(legacy::Single build) { return ticks_for(build + single_whole(balance_rules().transport.airlift_seconds)); }

// By road or rail: built, held back behind the `queued` orders already on this route, then the
// route at its speed in whole metres a second.
inline Schedule overland(legacy::Single build, int queued, mow::sim::Fixed length, std::int64_t speed) {
    const legacy::Single departure = build + single_whole(std::int64_t{queued} * balance_rules().transport.departure_spacing_seconds);
    return {ticks_for(departure), ticks_for(departure + legacy::Single::from_fixed(length) / single_whole(speed))};
}

// By sea: built, held back behind the `ships_ahead` full ships already ordered, then the lane.
inline Schedule by_sea(legacy::Single build, int ships_ahead, mow::sim::Fixed lane, legacy::Single ship_speed) {
    const legacy::Single departure = build + single_whole(std::int64_t{ships_ahead} * balance_rules().transport.departure_spacing_seconds);
    return {ticks_for(departure), ticks_for(departure + legacy::Single::from_fixed(lane) / ship_speed)};
}

// By parachute, as first estimated: built, flown from `entry_x` at the map's west edge until
// `release` short of the drop at `drop_x`, then under canopy.
inline Schedule paradrop(legacy::Single build, mow::sim::Fixed drop_x, legacy::Single entry_x, mow::sim::Fixed release,
                         legacy::Single aircraft_speed) {
    legacy::Single run = legacy::Single::from_fixed(drop_x) - entry_x - legacy::Single::from_fixed(release);
    if (run < legacy::Single()) run = legacy::Single();
    return {ticks_for(build), ticks_for(build + run / aircraft_speed + single_whole(balance_rules().transport.parachute_seconds))};
}

// A drop in the air, `distance` from its zone and not yet over it: the rest of the flight to the
// release point, then the canopy.
inline std::uint32_t drop_flight_ticks(legacy::Single distance, mow::sim::Fixed release, legacy::Single aircraft_speed) {
    return ticks_for((distance - legacy::Single::from_fixed(release)) / aircraft_speed + single_whole(balance_rules().transport.parachute_seconds));
}

// A cargo ship under way, `distance` from the berth, which it has reached at `reach`.
inline std::uint32_t sailing_ticks(legacy::Single distance, legacy::Single reach, legacy::Single ship_speed) {
    legacy::Single left = distance - reach;
    if (left < legacy::Single()) left = legacy::Single();
    // (distance over speed first, then times the tick rate, as it was.)
    return ticks_for(left / ship_speed);
}

// How much longer a trip of `distance` should take, in whole ticks: the single-precision
// milliseconds the HUD's estimate was, as the fewest whole ticks that last that long.
inline std::uint32_t estimate_ticks(legacy::Single distance, legacy::Single speed) {
    if (distance < legacy::Single()) distance = legacy::Single();
    return (distance / speed * single_whole(1000)).ticks_covering_ms();
}

}  // namespace rts::transport
