#pragma once

// A saved game: the whole simulation (Simulation::write_full_state) inside a small versioned
// container that is checked before any of it is parsed.
//
//   bytes 0..3   the letters "MOWS"
//   u32          format version (kSaveFormatVersion)
//   u32          the tick the save was taken at
//   u64          the length of the state that follows
//   u64          FNV-1a 64 of the state bytes (the same value full_state_hash() gives)
//   ...          the state
//
// Little-endian throughout. A file with another version is REFUSED with a message that names
// both versions; it is never guessed at or half-read. Changing what the state holds or how it is
// laid out means bumping kSaveFormatVersion, and (when there is something worth carrying over)
// writing a migration that reads the old version; the first version to need one is the
// fixed-point change, which alters every number, so old saves are expected to be refused then.
//
// Versions: 1 the first container (S13c). 2 game speed, the frame accumulator and the last tick's
// wall time left the state: they are pacing, owned by the bridge's frame clock (S14a).
// 3 the fixed-point stage began (S15): terrain, roads, off-road settings, the spatial grid and
// airfield approaches hold Fixed values as raw 64-bit integers. Later slices of Stage D change
// more of the state and bump this again when they land.
// 4 the pathfinding grids (cell size, origin, traversal costs) are Fixed raw integers (S16).
// 5 weapon reloads and shell ages are whole ticks (S18).
// 6 the vision map's terrain heights are Fixed raw integers (S19).
// 7 timers are tick counts (S23b). 8 to 10 resources, supplies and health are Amount (S24a).
// 11 territorial control: positions are Fixed, costs Amount, FOB assembly a tick count (S24b-3).
// 12 the power grid, its work orders and each side's Power are Fixed and Amount. 13 ports.
// 14 control points (capture still as a single's bit pattern) and reinforcement delivery.
// 15 to 17 structure sites and builds, production and the economy, and roads. 18 transport: landing
// zones, routes and drop points are Fixed. 19 fuel shipments: Fixed, and their estimates ticks.
// 20 logistics: facilities, aircraft speeds and return estimates and contacts' places are Fixed,
// a contact's freshness is a count of ticks, and "no way home" is marked, not infinity.
// 21 weapons and fire solutions are Fixed and each weapon's reload is a count of ticks.
// 22 shells in flight are Fixed.
// 23 unit data on each unit (speed, sight, radar and cruise altitude) is Fixed.
// 24 the AI's memory and its style and difficulty are Fixed, Amount and ticks.
// 25 to 28 sight sources, the theatre and its buildings, the command scale, sightings and radar
// contacts. 29 positions and movement: units' places, velocities, steering, standing orders, flight
// plans and the logistics caches are Fixed, headings are binary angles, and each ground unit keeps
// its reversing angle both ways. 30 two sides may each keep their own intelligence records: the
// clock's observer byte and each record say which. A one-side match's bytes are as in 29.
// 31 the build grid: each structure site claim says whether its earthworks are still to be done.
// 32 unit groups: after the territory, the table of grouped units and the group each belongs to.
//
// What a save does not carry: the content (unit stats, balance figures, scenarios) it was made
// with. There is a hash of it (src/content/content_hash.hpp), which peers compare when they
// connect; a save does not record it yet. Recording it would bump the version and refuse older
// saves, which is the user's to decide.

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace rts {

class Simulation;

inline constexpr uint32_t kSaveFormatVersion = 32;

std::vector<uint8_t> save_to_bytes(const Simulation& simulation);

// Replaces `simulation` from a save. Returns empty on success, otherwise why not; on failure
// the simulation is exactly as it was.
std::string load_from_bytes(Simulation& simulation, std::span<const uint8_t> bytes);

}  // namespace rts
