#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "simulation/coord.hpp"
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
    Coord center_x, center_y;
    Coord radius;
    ZoneType type = ZoneType::RECONZONE;
    TerritorialControlState state = TerritorialControlState::NEUTRAL;
    FactionId controlling_faction;
    uint32_t entry_tick = 0;
    uint32_t last_update_tick = 0;
    Coord security_score = 0.0f;
    Coord progress_value = 0.0f;
    uint32_t state_entry_tick = 0;
    std::vector<EntityId> assigned_units;
};

// Zone grid forward declaration
class ZoneGrid;

// Installation state for territorial control
struct InstallationState {
    InstallationType type;
    bool active = false;
    bool constructing = false;
    FactionId faction;
    Coord construction_progress = 0.0f;
    Coord construction_cost = 0.0f;
    Coord production_bonus = 0.0f;
    Coord defense_bonus = 0.0f;
    Coord view_range_bonus = 0.0f;
    bool provides_logsitics = false;
    bool supports_air_operations = false;
    bool supports_naval_operations = false;
};

// Territorial control manager interface
class TerritorialControlManager {
public:
    // Every field that can change what happens next, in a fixed order, for the
    // full-state hash and save files. See src/simulation/manager_state.cpp.
    void write(mow::sim::ByteWriter& out) const;
    // The mirror of write(): replaces this state from bytes. False (state unspecified, the
    // caller discards it) when the buffer is short or names something that cannot exist.
    bool read(mow::sim::ByteReader& in);

    // Zone management
    void assign_zone(Coord x, Coord y, Coord radius, ZoneType zone_type, FactionId faction);
    void update_zone_state(Coord x, Coord y, Coord radius, TerritorialControlState state);
    
    // Get zone information
    ZoneType get_zone_at(Coord x, Coord y) const;
    TerritorialControlState get_control_state(Coord x, Coord y) const;
    FactionId get_controlling_faction(Coord x, Coord y) const;
    
    // Progression
    bool can_progress_to(ZoneType from, ZoneType to) const;
    Coord calculate_progress_rate(ZoneType zone, FactionId faction) const;
    
    // Installations
    void add_installation(Coord x, Coord y, InstallationType type, FactionId faction);
    void remove_installation(Coord x, Coord y, InstallationType type);
    InstallationState get_installation_at(Coord x, Coord y) const;
    bool has_active_installation(FactionId faction, InstallationType type) const;
    bool get_active_installation_position(FactionId faction, InstallationType type, Coord& x, Coord& y) const;
    size_t active_installation_count(FactionId faction, InstallationType type) const;
    bool get_active_installation_position_near(FactionId faction, InstallationType type, Coord query_x, Coord query_y, Coord max_distance, Coord& x, Coord& y) const;
    struct ActiveInstallation {
        Coord x, y;
        InstallationType type;
        FactionId faction;
    };
    // Every finished installation, in the order they were added.
    std::vector<ActiveInstallation> active_installations() const;
    
    // Unit capabilities
    bool has_capability(Entity entity, SeizureCapability capability) const;
    void assign_capability(Entity entity, SeizureCapability capability);
    void remove_capability(Entity entity, SeizureCapability capability);
    
    // Unit-to-zone assignment
    void assign_unit_to_zone(Entity entity, Coord x, Coord y);
    void remove_unit_from_zone(Entity entity, Coord x, Coord y);
    void update_unit_zone_assignment(Entity entity, Coord x, Coord y);
    
    // Zone progression
    void update_zone_progression(Coord x, Coord y, Coord radius);
    void process_zone_progression();
    
    // Combat presence and security
    void add_combat_presence(Coord x, Coord y, Coord radius, FactionId faction);
    void remove_combat_presence(Coord x, Coord y, Coord radius, FactionId faction);
    // Zone queries
    size_t zone_count() const { return zones_.size(); }
    const std::vector<ZoneData>& get_zones() const { return zones_; }
    

    Coord get_security_score(Coord x, Coord y, FactionId faction) const;
    
    // Lifecycle
    void reset();
    void update();   // one tick
    
private:
    struct InstallationData {
        Coord x, y;
        InstallationType type;
        FactionId faction;
        uint32_t built_tick = 0;
        bool constructing = false;
        Coord construction_progress = 0.0f;
        Coord construction_cost = 0.0f;
        uint32_t construction_started_tick = 0;
    };
    
    std::vector<InstallationData> installations_;
    std::map<EntityId, std::vector<SeizureCapability>> unit_capabilities_;
    std::vector<ZoneData> zones_;
};

} // namespace rts
