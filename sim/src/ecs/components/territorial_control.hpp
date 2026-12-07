#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "simulation/number_types.hpp"
#include "ecs/entity.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

// Territorial control states
enum class TerritorialControlState : uint8_t {
    NEUTRAL = 0,              // Unclaimed land, no faction presence
    CLAIMED = 1,              // Claimed but not secured
    SECURED = 2,              // Secured with combat presence
    CONSOLIDATED = 3,         // Consolidated with infrastructure
    ESTABLISHED = 4,          // Fully established as territory
    CONTESTED = 5             // Under active enemy fire/assault
};

// Zone types - progressive territorial control
enum class ZoneType : uint8_t {
    RECONZONE = 0,            // Reconnaissance zone - initial entry point
    SEIZUREZONE = 1,          // Seizure zone - combat operations
    SECUREZONE = 2,           // Secured zone - friendly control
    CONSOLIDATIONZONE = 3,    // Consolidation zone - infrastructure buildout
    ESTABLISHMENTZONE = 4,    // Establishment zone - permanent presence
    FOBZONE = 5,              // Forward Operating Base zone
    LOGISTICSZONE = 6,        // Logistics support zone
    HELIPADZONE = 7           // Helipad/landing zone
};

} // namespace rts

#include "factions.hpp"
#include "capabilities.hpp"
#include "unit_group.hpp"

namespace rts {

// Site/Installation types
enum class InstallationType : uint8_t {
    COMMAND_POST = 0,
    FORWARD_OPERATING_BASE = 1,
    LOGISTICS_HUB = 2,
    RECON_STATION = 3,
    DEFENSIVE_BATTERY = 4,
    AIRFIELD = 5,
    NAVAL_BASE = 6
};

// Zone data for territorial control
struct ZoneData {
    Fixed center_x, center_y;
    Fixed radius;
    ZoneType type = ZoneType::RECONZONE;
    TerritorialControlState state = TerritorialControlState::NEUTRAL;
    FactionId controlling_faction;
    uint32_t entry_tick = 0;
    uint32_t last_update_tick = 0;
    Fixed security_score;
    Fixed progress_value;
    uint32_t state_entry_tick = 0;
    std::vector<EntityId> assigned_units;
};

// A forward operating base takes its build time (balance.json, forward_base) to assemble and is
// usable one tick after that: the progress used to be a float sum of 0.005 a tick, which after the
// shipped 200 ticks was still just short of 1. The user chose to keep that timing; it is counted in
// whole ticks.
uint32_t forward_base_ready_ticks();

// Installation state for territorial control
struct InstallationState {
    InstallationType type;
    bool active = false;
    bool constructing = false;
    FactionId faction;
    // For views: 0 to 1 over the nominal build time, short of 1 until the installation is active.
    Fixed construction_progress;
    Amount construction_cost;
    Amount production_bonus;
    Amount defense_bonus;
    Fixed view_range_bonus;
    bool provides_logsitics = false;
    bool supports_air_operations = false;
    bool supports_naval_operations = false;
};

// An installation as the match holds it.
struct InstallationData {
    Fixed x, y;
    InstallationType type;
    FactionId faction;
    uint32_t built_tick = 0;
    bool constructing = false;
    uint32_t construction_ticks = 0;   // ticks of assembly done, while constructing
    Amount construction_cost;
    uint32_t construction_started_tick = 0;
};

// A finished installation, as the queries list them.
struct ActiveInstallation {
    Fixed x, y;
    InstallationType type;
    FactionId faction;
};

// Territory, as plain data: a world resource. The rules are territory/installations.hpp,
// territory/zones.hpp and system "territory" (territory/forward_base_system.hpp). The units'
// capabilities are components (ecs/components/capabilities.hpp).
struct TerritoryState {
    // Every installation, finished or not, in the order they were added.
    std::vector<InstallationData> installations;
    // Zones are saved state that only tests add to: no match makes one.
    std::vector<ZoneData> zones;
};

// Every field of territory that can change what happens next, in a fixed order, for the
// full-state hash and save files (simulation/manager_state.cpp). This section of a save holds the
// units' capability table between the installations and the zones, where it always was. Reading
// returns false (state unspecified, the caller discards it) when the buffer is short or names
// something that cannot exist.
void write_territory(mow::sim::ByteWriter& out, const TerritoryState& state, const CapabilityTable& capabilities);
bool read_territory(mow::sim::ByteReader& in, TerritoryState& state, CapabilityTable& capabilities);
// Which group each grouped unit belongs to (ecs/components/unit_group.hpp), in ascending unit id.
void write_unit_groups(mow::sim::ByteWriter& out, const GroupTable& groups);
bool read_unit_groups(mow::sim::ByteReader& in, GroupTable& groups);

} // namespace rts
