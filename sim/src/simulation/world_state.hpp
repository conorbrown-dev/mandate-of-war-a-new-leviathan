#pragma once
// Plain structs for the world's resources (the list of all of them is in world.hpp).
//
// Plain data, one struct to a subject, so that a system can say which of them it reads and which
// it writes. Simulation owns one of each. What decides anything is written, field by field, by
// Simulation::write_full_state (simulation_state.cpp), which also lists what is left out and why;
// a field added here must be added there in the same change.

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

#include "combat/presentation_event.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/entity.hpp"
#include "network/types.hpp"
#include "pathfinding/pathfinding.hpp"
#include "simulation/control_point_battle.hpp"
#include "simulation/fuel_supply.hpp"
#include "simulation/number_types.hpp"
#include "simulation/order_state.hpp"
#include "simulation/radio_events.hpp"
#include "simulation/sighting_log.hpp"
#include "simulation/vision_map.hpp"

namespace rts {

inline constexpr std::size_t kSideCount = 3;

// Steps to the metre in a command's positions: kFineCommandScale in a theatre of 327 m or less,
// which a 16-bit count of hundredths spans, and 1 in a larger one.
inline constexpr int32_t kFineCommandScale = 100;

// The clock, and the switches of a run.
struct RunState {
    uint32_t tick = 0;
    bool running = false;
    bool ai_enabled = true;
    // The system that keeps the observing sides' last-known records (track_player_intelligence):
    // one side, or in a two-player match both. `second_observer` has the second one's bit.
    bool intelligence_tracking = false;
    FactionId intelligence_observer = FactionId::ELITE_PRECISION;
    uint8_t second_observer = 0;
    uint8_t observer_mask() const {
        return static_cast<uint8_t>((1u << static_cast<unsigned>(intelligence_observer)) | second_observer);
    }
    int32_t command_position_scale = kFineCommandScale;
};

// Every command the match has run, oldest first.
using CommandLog = std::vector<InputCommand>;

// Navigation, one grid each for the ground, the sea and the air.
struct NavigationGrids {
    Pathfinding ground{320, 320, Fixed::one(), Fixed::from_int(-160), Fixed::from_int(-160)};
    Pathfinding naval{320, 320, Fixed::one(), Fixed::from_int(-160), Fixed::from_int(-160)};
    Pathfinding air{320, 320, Fixed::one(), Fixed::from_int(-160), Fixed::from_int(-160)};
};

// The theatre as a scenario sized it.
struct TheaterState {
    Fixed width;
    Fixed height;
    bool water_rules = false;
};

// Units a side holds. Recounted every tick so deaths free slots; creation increments.
struct UnitRoster {
    std::array<int, kSideCount> counts{};
    // Unset until a host sets one (or a saved state is read): the cap is then the data's. The data
    // is not read here, because a Simulation may be made before the data folder is known.
    std::optional<int> cap_override;
};

// Ground a queued or finished structure stands on. x and y are exactly the queued job's target,
// which is how finished earthworks find the pad to level.
struct SiteClaim {
    Fixed x, y, half_x, half_y, pad_height;
    // True from queueing until the site's earthworks job finishes; a site that needs none never has
    // it. While it is set no other footprint may share one of the site's height samples.
    bool earthworks_pending = false;
};

// Claimed building ground, and the units on their way to take a Materials site.
struct SiteState {
    std::vector<SiteClaim> claims;
    std::vector<SiteCapture> captures;
};

// Fuel: the units on their way to take a depot, the shipments under way, and the burn.
struct FuelState {
    std::vector<FuelCapture> captures;
    std::vector<FuelShipment> shipments;
    std::array<std::string, kSideCount> reasons{};   // HUD text, not state
    bool ground_burn = false;
    std::array<int, kSideCount> starved{};
};

// Work on the power grid (the grid itself is PowerGrid).
enum class PowerOrder : uint8_t { CAPTURE_STATION = 1, CAPTURE_LINE = 2, SEVER_LINE = 3, REPAIR_LINE = 4 };
struct PowerTask {
    EntityId unit = INVALID_ENTITY;
    PowerOrder order = PowerOrder::CAPTURE_LINE;
    uint32_t target = 0;
    Fixed x;
    Fixed y;
};
struct PowerWorkState {
    std::vector<PowerTask> tasks;
    std::array<std::string, kSideCount> notices{};   // HUD text, not state
};

// Forces arrive by transport.
struct InboundForce {
    FactionId faction;
    UnitType type;
    uint32_t arrive_tick;
    // A paratroop drop lands at its drop point instead of the landing site.
    bool airdrop = false;
    Fixed drop_x{};
    Fixed drop_y{};
    // Orders the drop count from, so each paratrooper lands on its own spot.
    uint32_t drop_sequence = 0;
    // A stick jumps together from one aircraft: units still to land, and
    // how many are already down (always 1 and 0 for anything but a drop).
    int count = 1;
    int dropped = 0;
    // A drop flies in on a cargo aircraft once its unit is ready. It is
    // released over the zone; if the aircraft is shot down first it is lost.
    uint32_t launch_tick = 0;
    EntityId transport = INVALID_ENTITY;
    bool released = false;
    // AIR is the original airfield delivery. ROAD and RAIL use authored
    // ground corridors and unload at their respective terminal.
    uint8_t route_mode = 0;
    uint32_t order_id = 0;
    // SEA: the port the cargo ship is bound for.
    uint32_t port_id = 0;
    // A warship ordered at a port: it is launched at the berth, not shipped.
    bool naval_build = false;
};
enum class GroundTransport : uint8_t { AIR = 0, ROAD = 1, RAIL = 2, SEA = 3 };
struct TransportRoute {
    bool enabled = false;
    Fixed entry_x, entry_y;
    Fixed terminal_x, terminal_y;
};
struct TransportState {
    bool by_transport = false;
    std::array<bool, kSideCount> has_landing_zone{};
    std::array<std::array<Fixed, 2>, kSideCount> landing_zones{};
    std::vector<InboundForce> inbound;
    std::array<std::array<TransportRoute, 2>, kSideCount> routes{};
    uint32_t next_order_id = 1;
    uint32_t paradrop_sequence = 0;
    // Drops and cargo ships lost on their way, since the match began.
    std::array<int, kSideCount> paradrops_lost{};
    std::array<int, kSideCount> ships_lost{};
};

// The match and how it ends.
struct MatchState {
    EntityId player_post = INVALID_ENTITY;
    EntityId enemy_post = INVALID_ENTITY;
    int result = -1;          // -1 playing, 0 player won, 1 enemy won, 2 draw
    int victory_reason = 0;   // 0 command post, 1 key sites
    FactionId player_faction = FactionId::ELITE_PRECISION;
    FactionId enemy_faction = FactionId::MASS_WARFARE;
    std::vector<EntityId> key_sites;
    int key_sites_required = 0;
    uint32_t key_site_hold_ticks_required = 0;
    std::array<int, kSideCount> key_sites_held{};
    std::array<uint32_t, kSideCount> key_site_hold_ticks{};
    uint32_t start_tick = 0;
};

// A source of sight that outlasts a refresh: a command post or a finished structure.
struct VisionSource { FactionId faction; Fixed x, y, radius, eye_height; };

// What each side sees and remembers.
struct SightState {
    FactionSightings sightings{};
    uint32_t terrain_revision = 0;
    std::vector<VisionSource> sources;
    VisionMap vision;
    VisionMap intel;
    std::array<std::vector<std::array<Fixed, 2>>, kSideCount> radar_contacts;
    bool active = false;
    uint32_t revision = 0;
};

// No-fog combat uses per-faction observer lists built once for the combat phase. Sight still
// reads live positions and health for each candidate. Rebuilt on every use: not state.
struct CombatObservers {
    std::array<std::vector<EntityId>, kSideCount> by_side{};
    bool active = false;
};

// Which sides have anything in each coarse cell: movement asks it whether an enemy is near.
struct ContactGrid {
    std::array<uint8_t, 128 * 128> cells{};
};

// What the view is told about: combat and radio events. No rule reads them; not state.
struct AirThreat { bool active = false; uint32_t last_seen_tick = 0; };
struct PresentationEvents {
    uint64_t combat_sequence = 0;   // Monotonic even across match resets.
    std::array<uint64_t, kSideCount> combat_viewer_sequences{};
    std::deque<CombatPresentationEvent> combat;
    std::array<uint64_t, kSideCount> radio_sequences{};   // Monotonic across resets.
    std::array<std::deque<RadioEvent>, kSideCount> radio;
    std::array<AirThreat, kSideCount> air_threats{};
};

// What engineers have handed to the production line, in the order it happened.
struct BuildLog {
    std::vector<PlacedBuild> placed;
};

// Recorded orders being fed back (play_back_commands). How orders are supplied, not state.
struct PlaybackScript {
    std::vector<InputCommand> orders;
    std::size_t cursor = 0;
};

}  // namespace rts
