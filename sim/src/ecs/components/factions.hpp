#pragma once

#include "simulation/coord.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace rts {

enum class FactionId : uint8_t {
    ELITE_PRECISION = 0,
    MASS_WARFARE = 1,
    INDUSTRIAL_EXPERIMENTAL = 2
};

std::string faction_name(FactionId faction);

// Unit capability tags for Forward Seizure operations
enum class SeizureCapability : uint8_t {
    RECON = 0,
    SEIZURE = 1,
    SECURE = 2,
    CONSTRUCT_FOB = 3,
    CONSTRUCT_LOGISTICS = 4,
    ESTABLISH_BASE = 5,
    DEFEND = 6,
    HARVEST_SECURED = 7
};

// A unit type is the numeric id of an entry in data/unit_faction_stats.json, and
// any id in that file is valid. These names exist only so tests and authored
// scenarios can refer to the base roster; gameplay must read unit data instead.
enum class UnitType : uint8_t {
    // Elite Precision (Faction A)
    ELITE_MAIN_BATTLE_TANK = 0,
    ELITE_LONG_RANGE_ARTILLERY = 1,
    ELITE_ANTI_AIR = 2,
    
    // Mass Warfare (Faction B)
    MASS_SWARM_TANK = 3,
    MASS_ASSAULT_VEHICLE = 4,
    MASS_ANTI_AIR = 5,
    
    // Industrial/Experimental (Faction C)
    INDUSTRIAL_MBT = 6,
    INDUSTRIAL_MISSILE_PLATFORM = 7,
    INDUSTRIAL_ENGINEERING = 8,

    // Goal 04 air prototypes
    ELITE_T1_FIGHTER = 9,
    ELITE_T1_VTOL = 10,
    ELITE_PATROL_BOAT = 11
};

// Gameplay-stabilization limit on live mobile units per player, commander
// included. A player is one FactionId until the simulation models multiple
// players per faction. Structures do not count.
constexpr int MAX_UNITS_PER_PLAYER = 2000;

// Aircraft fly here unless their unit data gives flight_altitude_m.
constexpr float DEFAULT_FLIGHT_ALTITUDE_METERS = 1500.0f;

struct WeaponProfile {
    Amount damage;
    float range = 0.0f;
    float fire_rate = 1.0f;
    float projectile_speed = 1.0f;
    float aoe_radius = 0.0f;
    float lead_bias = 0.0f;
    bool hits_ground = true;
    bool hits_air = false;
    // Highest target altitude, in metres, this weapon can engage.
    float max_target_altitude = 15000.0f;
};

struct UnitPrototype {
    std::string name;
    float material_cost;
    float build_time_seconds;
    float hp;
    float speed;
    float range;
    float view_range;
    UnitType type;
    FactionId faction;
    // Strategic authorization metadata. It is intentionally not evaluated by
    // tactical acquisition until the strategic Research migration.
    std::vector<std::string> research_prerequisites;
    bool is_naval = false;
    bool is_aircraft = false;
    bool requires_runway = false;
    float payload = 0.0f;
    float operational_range = 0.0f;
    float operational_energy = 0.0f;
    float operational_material = 0.0f;
    float max_airborne_time_seconds = 0.0f;
    // Above zero, this aircraft flies a flight plan: straight from off the map to
    // a point set when ordered, on station this long, then off the map. It uses
    // no airfield and takes no further orders.
    float recon_loiter_seconds = 0.0f;
    // Cruise altitude in metres. A weapon engages an aircraft in flight only when
    // its max_target_altitude reaches this high.
    float flight_altitude = 0.0f;
    float energy_consumption_rate = 0.0f;
    float material_consumption_rate = 0.0f;
    // Presentation-only stable reference. Gameplay never derives behavior
    // from a donor model path, mesh name, or dimensions.
    std::string visual_id;
    std::string content_id = "";
    std::string key = "";
    std::string nato_symbol = "";
    std::string strategic_icon = "";
    bool construction_unit = false;
    // Light enough to be dropped by parachute from a transport aircraft.
    bool airdrop = false;
    // The aircraft that flies a side's fuel shipments in. Never ordered or built.
    bool cargo_transport = false;
    // Fuel a ground vehicle draws from its side's store per kilometre driven,
    // when the scenario turns ground fuel burn on.
    float fuel_per_km = 0.0f;
    WeaponProfile weapon = {};
    std::vector<SeizureCapability> capabilities = {};
    // Ground-motion tuning is content-owned so factions and chassis can diverge
    // without simulation type checks. These fields are ignored by air and naval
    // prototypes.
    float steering_acceleration = 5.0f;
    float steering_deceleration = 8.0f;
    float steering_turn_rate = 1.8f;
    float steering_turn_rate_at_speed = 1.0f;
    float steering_minimum_turn_radius = 8.0f;
    float steering_max_reverse_speed = 0.0f;
    float steering_reverse_preference_threshold = 2.2f;
    float steering_response = 1.0f;
    // Radians/second available only while slowing below normal driving speed.
    // Zero preserves radius-only steering for legacy content.
    float steering_maneuver_turn_rate = 0.0f;
    bool steering_can_pivot_turn = false;
    float intel_range = 0.0f;
    // Half the hull length in metres. Ground units are pushed apart until
    // their centres are at least the sum of their radii apart.
    float footprint_radius = 4.0f;
    // Infantry formations: the number of soldiers one unit stands for (a company,
    // brigade or division). Zero for everything else. A formation's strength is
    // its hit points, and its firepower falls with them (see CombatManager).
    int soldiers = 0;
    // Unit echelon name for display and map markers: company, brigade, division.
    std::string echelon = "";
    // How many soldier figures the presentation draws at full strength.
    int figures = 0;
};

// Share of its soldiers a unit still has, from 0 to 1. An infantry formation fights with the
// strength it has left: its damage per shot is scaled by this. Every other unit
// (soldiers == 0) always returns 1.
inline Amount formation_strength_fraction(int soldiers, Amount hp, Amount max_hp) {
    if (soldiers <= 0 || max_hp <= Amount::zero()) return Amount::one();
    return mow::sim::clamp(Amount::from_ratio(hp.raw(), max_hp.raw()), Amount::zero(), Amount::one());
}

// Unit production data keyed by UnitType
const std::unordered_map<UnitType, UnitPrototype>& get_unit_prototypes();

// Faction starting conditions
struct FactionStartData {
    FactionId faction_id;
    std::string name;
    float start_material;
    float start_energy;
    std::vector<UnitType> start_units;
    float production_bonus_metal;  // % bonus to metal production
    float production_bonus_energy; // % bonus to energy production
    float unit_cost_discount;      // % discount on unit production
};

// Faction data keyed by FactionId
const std::unordered_map<FactionId, FactionStartData>& get_faction_start_data();
// Reads a file from the game data folder (data/, or RTS_DATA_ROOT). Throws when missing.
std::string read_game_data(const char* filename);

// Parses the contents of a unit data file. Throws on invalid content.
std::unordered_map<UnitType, UnitPrototype> parse_unit_catalog(const std::string& json);
std::optional<UnitType> unit_type_from_key(const std::string& key);

// Research project structure
struct ResearchProject {
    std::string id;
    std::string name;
    std::vector<std::string> prerequisites;
    float cost_per_tick;
    float total_cost;
    float build_time_seconds;
    bool completed;
    std::vector<UnitType> unlocks;
};

// Research projects keyed by project ID
const std::unordered_map<std::string, ResearchProject>& get_research_projects();


} // namespace rts
