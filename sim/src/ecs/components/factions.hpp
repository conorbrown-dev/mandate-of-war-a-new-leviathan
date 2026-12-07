#pragma once

#include "simulation/number_types.hpp"
#include "ecs/components/weapon.hpp"
#include "simulation/legacy_single.hpp"
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace rts {

enum class FactionId : uint8_t {
    ELITE_PRECISION = 0,
    MASS_WARFARE = 1,
    INDUSTRIAL_EXPERIMENTAL = 2
};

std::string faction_name(FactionId faction);

// Whether this names one of the three. A reader of saved bytes asks: several tables hold one row a
// side and are indexed by this number as it is.
inline bool names_a_side(FactionId faction) { return static_cast<uint8_t>(faction) <= static_cast<uint8_t>(FactionId::INDUSTRIAL_EXPERIMENTAL); }

// The same for a holder kept as a whole number, where -1 is nobody.
inline bool names_a_side_or_nobody(int holder) { return holder >= -1 && holder <= static_cast<int>(FactionId::INDUSTRIAL_EXPERIMENTAL); }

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

// The most the cap on live mobile units per player (commander included, structures not) may
// be. The cap a match uses is the data's (balance.json, economy.unit_cap_per_player). A player is one FactionId until the simulation models
// multiple players per faction.
constexpr int MAX_UNITS_PER_PLAYER = 2000;

struct WeaponProfile {
    Amount damage;
    Fixed range;                              // metres
    // Seconds between shots, as single precision holds the data's figure: the reload and the
    // first-shot delay are counted from it (combat/legacy_timing.hpp).
    legacy::Single reload_seconds = legacy::Single::from_int(1);
    Fixed projectile_speed = Fixed::one();    // metres a second
    Fixed aoe_radius;                         // metres
    Fixed lead_bias;
    bool hits_ground = true;
    bool hits_air = false;
    // Highest target altitude, in metres, this weapon can engage. The unit reader gives every
    // prototype one: the data's, or the balance figures' default ceiling.
    Fixed max_target_altitude;
};

// Money, health, stores and rates are the data's decimal figures (Amount). Lengths, speeds and
// angles are the figure as single precision holds it, to 1/65536: the numbers the rules were built on.
struct UnitPrototype {
    std::string name;
    Amount material_cost;
    // The seconds as single precision holds them: every tick count made from a build time is summed
    // in single precision (combat/legacy_timing.hpp, simulation/transport_timing.hpp).
    legacy::Single build_time_seconds;
    Amount hp;
    Fixed speed;        // metres a second
    Fixed range;        // metres
    Fixed view_range;   // metres
    UnitType type;
    FactionId faction;
    // Strategic authorization metadata. It is intentionally not evaluated by
    // tactical acquisition until the strategic Research migration.
    std::vector<std::string> research_prerequisites;
    bool is_naval = false;
    bool is_aircraft = false;
    bool requires_runway = false;
    Amount payload;
    Fixed operational_range;   // metres
    Amount operational_energy;
    Amount operational_material;
    // How long an aircraft may stay up (max_airborne_time_seconds), in ticks; zero for others.
    std::uint32_t max_airborne_ticks = 0;
    // Above zero, this aircraft flies a flight plan: straight from off the map to
    // a point set when ordered, on station this many ticks, then off the map. It uses
    // no airfield and takes no further orders.
    std::uint32_t recon_loiter_ticks = 0;
    // Cruise altitude in metres. A weapon engages an aircraft in flight only when
    // its max_target_altitude reaches this high.
    Fixed flight_altitude;
    Amount energy_consumption_rate;     // a second
    Amount material_consumption_rate;   // a second
    // Presentation-only stable reference. Gameplay never derives behavior
    // from a donor model path, mesh name, or dimensions.
    std::string visual_id;
    std::string content_id = "";
    std::string key = "";
    std::string nato_symbol = "";
    std::string strategic_icon = "";
    bool construction_unit = false;
    // Long-range support (tactical missile launchers). The AI does not mass-produce these as its fighting line.
    bool support_unit = false;
    // Light enough to be dropped by parachute from a transport aircraft.
    bool airdrop = false;
    // The aircraft that flies a side's fuel shipments in. Never ordered or built.
    bool cargo_transport = false;
    // Fuel a ground vehicle draws from its side's store per kilometre driven,
    // when the scenario turns ground fuel burn on.
    Amount fuel_per_km;
    WeaponProfile weapon = {};
    std::vector<SeizureCapability> capabilities = {};
    // Ground-motion tuning is content-owned so factions and chassis can diverge
    // without simulation type checks. These fields are ignored by air and naval
    // prototypes. A ground unit's data must give them all; the others hold the balance
    // figures' unit_defaults, which the unit reader fills in, as it does the footprint
    // radius and an aircraft's flight altitude.
    Fixed steering_acceleration;
    Fixed steering_deceleration;
    Fixed steering_turn_rate;
    Fixed steering_turn_rate_at_speed;
    Fixed steering_minimum_turn_radius;
    Fixed steering_max_reverse_speed;
    // The one authored angle, kept twice (GroundSteering says why). Neither is worked out from
    // the other: a cosine taken from the radians after rounding to 1/65536 would move, and an
    // anti-air vehicle would back away within a slightly different angle.
    Fixed steering_reverse_preference_threshold;   // radians
    mow::sim::Angle steering_reverse_preference_angle;   // the same figure
    Fixed steering_response;
    // Radians/second available only while slowing below normal driving speed.
    // Zero preserves radius-only steering for legacy content.
    Fixed steering_maneuver_turn_rate;
    bool steering_can_pivot_turn = false;
    Fixed intel_range;
    // Half the hull length in metres. Ground units are pushed apart until
    // their centres are at least the sum of their radii apart.
    Fixed footprint_radius;
    // Infantry formations: the number of soldiers one unit stands for (a company,
    // brigade or division). Zero for everything else. A formation's strength is
    // its hit points, and its firepower falls with them (see combat::resolve_fire).
    int soldiers = 0;
    // Unit echelon name for display and map markers: company, brigade, division.
    std::string echelon = "";
    // How many soldier figures the presentation draws at full strength.
    int figures = 0;
    // Submarines: above zero, the boat runs submerged. A side sees it only while one of its own
    // ships or ground units is within this many metres, besides having sight of the spot
    // (fog_of_war/sight.hpp). Zero for every other unit.
    Fixed submerged_detection_range;
    // How many of this unit one order brings, as a group that takes every order together (units/
    // unit_groups.hpp). Zero means the default: the balance figures' economy.ground_group_size for a
    // fighting ground vehicle, one for everything else. Only fighting ground vehicles are grouped.
    int group_size = 0;
};

// Share of its soldiers a unit still has, from 0 to 1. An infantry formation fights with the
// strength it has left: its damage per shot is scaled by this. Every other unit
// (soldiers == 0) always returns 1.
inline Amount formation_strength_fraction(int soldiers, Amount hp, Amount max_hp) {
    if (soldiers <= 0 || max_hp <= Amount::zero()) return Amount::one();
    return mow::sim::clamp(Amount::from_ratio(hp.raw(), max_hp.raw()), Amount::zero(), Amount::one());
}

// The catalogs are ordered by their keys, so that a loop over one visits it in the same order on
// every machine. A rule that picks one entry out of several still says which (the cheapest, the
// lowest id), rather than leaning on that order.
using UnitCatalog = std::map<UnitType, UnitPrototype>;

// Unit production data keyed by UnitType
const UnitCatalog& get_unit_prototypes();

// Faction starting conditions
struct FactionStartData {
    FactionId faction_id;
    std::string name;
    Amount start_material;
    Amount start_energy;
    std::vector<UnitType> start_units;
    Amount production_bonus_metal;  // % bonus to metal production
    Amount production_bonus_energy; // % bonus to energy production
    Amount unit_cost_discount;      // % discount on unit production
};

using FactionStartCatalog = std::map<FactionId, FactionStartData>;

// Faction data keyed by FactionId
const FactionStartCatalog& get_faction_start_data();
std::optional<UnitType> unit_type_from_key(const std::string& key);

// A time the data gives in seconds, as the whole ticks the old countdown of its milliseconds took
// (combat/legacy_timing.hpp).
std::uint32_t countdown_ticks_of_data_seconds(Amount seconds);

// Research project structure
struct ResearchProject {
    std::string id;
    std::string name;
    std::vector<std::string> prerequisites;
    Amount cost_per_tick;
    Amount total_cost;
    std::uint32_t build_ticks;
    bool completed;
    std::vector<UnitType> unlocks;
};

using ResearchCatalog = std::map<std::string, ResearchProject>;

// Research projects keyed by project ID
const ResearchCatalog& get_research_projects();


} // namespace rts
