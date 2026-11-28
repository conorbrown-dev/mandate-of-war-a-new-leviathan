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

// Zone grid forward declaration  
class ZoneGrid;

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

// Zone grid forward declaration
class ZoneGrid;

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

// Territorial control manager interface
class TerritorialControlManager {
public:
    // Every field that can change what happens next, in a fixed order, for the
    // full-state hash and save files. See src/simulation/manager_state.cpp.
    // The units' capabilities are components (ecs/components/capabilities.hpp); this section of a save
    // holds their table between the installations and the zones, where it always was.
    void write(mow::sim::ByteWriter& out, const CapabilityTable& capabilities) const;
    // The mirror of write(): replaces this state from bytes. False (state unspecified, the
    // caller discards it) when the buffer is short or names something that cannot exist.
    bool read(mow::sim::ByteReader& in, CapabilityTable& capabilities);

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
    // Every installation, finished or not, in the order they were added: what system "territory"
    // assembles (territory/forward_base_system.hpp).
    std::vector<InstallationData>& installation_records() { return installations_; }

    // Zone management
    void assign_zone(Fixed x, Fixed y, Fixed radius, ZoneType zone_type, FactionId faction);
    void update_zone_state(Fixed x, Fixed y, Fixed radius, TerritorialControlState state);
    
    // Get zone information
    ZoneType get_zone_at(Fixed x, Fixed y) const;
    TerritorialControlState get_control_state(Fixed x, Fixed y) const;
    FactionId get_controlling_faction(Fixed x, Fixed y) const;
    
    // Progression
    bool can_progress_to(ZoneType from, ZoneType to) const;
    Amount calculate_progress_rate(ZoneType zone, FactionId faction) const;
    
    // Installations
    void add_installation(Fixed x, Fixed y, InstallationType type, FactionId faction);
    void remove_installation(Fixed x, Fixed y, InstallationType type);
    InstallationState get_installation_at(Fixed x, Fixed y) const;
    bool has_active_installation(FactionId faction, InstallationType type) const;
    bool get_active_installation_position(FactionId faction, InstallationType type, Fixed& x, Fixed& y) const;
    size_t active_installation_count(FactionId faction, InstallationType type) const;
    // The nearest finished one, no further than `max_distance` if there is one (it counts as
    // reached; a negative one finds nothing). Of two equally near, the one added later.
    bool get_active_installation_position_near(FactionId faction, InstallationType type, Fixed query_x, Fixed query_y,
                                               std::optional<Fixed> max_distance, Fixed& x, Fixed& y) const;
    struct ActiveInstallation {
        Fixed x, y;
        InstallationType type;
        FactionId faction;
    };
    // Every finished installation, in the order they were added.
    std::vector<ActiveInstallation> active_installations() const;
    
    // Unit-to-zone assignment
    void assign_unit_to_zone(Entity entity, Fixed x, Fixed y);
    void remove_unit_from_zone(Entity entity, Fixed x, Fixed y);
    void update_unit_zone_assignment(Entity entity, Fixed x, Fixed y);
    
    // Zone progression
    void update_zone_progression(Fixed x, Fixed y, Fixed radius);
    void process_zone_progression();
    
    // Combat presence and security
    void add_combat_presence(Fixed x, Fixed y, Fixed radius, FactionId faction);
    void remove_combat_presence(Fixed x, Fixed y, Fixed radius, FactionId faction);
    // Zone queries
    size_t zone_count() const { return zones_.size(); }
    const std::vector<ZoneData>& get_zones() const { return zones_; }
    

    Amount get_security_score(Fixed x, Fixed y, FactionId faction) const;
    
    // Lifecycle
    void reset();
    void update();   // one tick
    
private:
    
    std::vector<InstallationData> installations_;
    std::vector<ZoneData> zones_;
};

} // namespace rts
