#pragma once

// The balance figures the rules work from: prices, times, ranges, rates and thresholds. The game
// reads them from data/balance.json (content/balance_data.cpp); the simulation holds none of its
// own. Unit data, research, roads, off-road driving and the AI's styles have files and structs of
// their own.
//
// Every figure starts unset, and balance_rules() refuses a set with an unset figure or one out of
// range, so that a figure a source forgets can never act as zero.
//
// The visit_figures functions below are the one list of the figures: their names in the data file,
// their kinds and their limits. The reader, the check and the content hash all walk it. Each takes
// its struct apart with a structured binding, so a figure added to a struct and not to the list
// does not compile.

#include <cstdint>
#include <limits>
#include <string>

#include "ecs/components/factions.hpp"
#include "mow/sim/trig.hpp"
#include "simulation/number_types.hpp"

namespace rts {

// What a figure holds before a source gives it. No range below takes any of these.
inline constexpr Fixed kUnsetLength = Fixed::min();
inline constexpr Amount kUnsetAmount = Amount::min();
inline constexpr std::uint32_t kUnsetTicks = std::numeric_limits<std::uint32_t>::max();
inline constexpr int kUnsetCount = std::numeric_limits<int>::min();

// Where a structure may stand, and what levelling the ground for it costs.
struct StructureSiteRules {
    Fixed footprint_x = kUnsetLength;
    Fixed footprint_y = kUnsetLength;
    // Ground inside these limits takes the structure as it stands. A slope is rise over run, held
    // as exact millionths (0.45 has no exact binary fraction).
    Amount direct_slope = kUnsetAmount;
    Fixed direct_height_variation = kUnsetLength;
    // Ground inside these limits can be levelled first. Beyond them it is a
    // cliff or mountainside and stays unbuildable.
    Amount earthworks_slope = kUnsetAmount;
    Fixed earthworks_height_variation = kUnsetLength;
    // For each metre of mean depth to be cut or filled.
    Amount earthworks_material_per_meter = kUnsetAmount;
    Amount earthworks_fuel_per_meter = kUnsetAmount;
};

struct StructureKindRules {
    Amount metal_cost = kUnsetAmount;
    std::uint32_t build_ticks = kUnsetTicks;
    // Sight from the finished structure, and how far above the ground it looks from.
    Fixed view_range = kUnsetLength;
    Fixed eye_height = kUnsetLength;
    Amount power_demand = kUnsetAmount;   // megawatts
    StructureSiteRules site;
};

// Levelling ground: its price before the depth is counted, and how long it takes
// (structure_sites.hpp, earthworks_seconds).
struct EarthworksRules {
    Amount base_material = kUnsetAmount;
    Amount base_fuel = kUnsetAmount;
    int base_seconds = kUnsetCount;
    int seconds_per_meter = kUnsetCount;
    int longest_seconds = kUnsetCount;
};

// Sight from the command post and from units, and how far above the ground each looks from.
struct ObserverRules {
    Fixed command_post_footprint_x = kUnsetLength;
    Fixed command_post_footprint_y = kUnsetLength;
    Fixed command_post_view_range = kUnsetLength;
    Fixed command_post_eye_height = kUnsetLength;
    Fixed ground_eye_height = kUnsetLength;
    Fixed aircraft_eye_height = kUnsetLength;
};

struct StructureRules {
    StructureKindRules forward_outpost;
    StructureKindRules radar_mast;
    StructureKindRules airfield;
    StructureKindRules floodlight;
    EarthworksRules earthworks;
    ObserverRules observers;
    // The build grid: how many build cells span one ground navigation cell each way (a 125 m cell on
    // a 40 km theatre gives 31.25 m build cells at 4). Structures stand on whole build cells.
    int build_cells_per_nav_cell = kUnsetCount;
};

struct ForwardBaseRules {
    Amount material_cost = kUnsetAmount;
    Amount fuel_cost = kUnsetAmount;
    // The nominal time. A base is active one tick after it, a timing the user chose to keep.
    std::uint32_t build_ticks = kUnsetTicks;
    // An installation is found this far from a place asked about.
    Fixed installation_radius = kUnsetLength;
};

struct EconomyRules {
    // A resource site is picked within this distance of the click; a click this near an extractor
    // means it.
    Fixed site_claim_radius = kUnsetLength;
    Fixed extractor_tolerance = kUnsetLength;
    Fixed site_capture_radius = kUnsetLength;
    Amount extraction_per_tick = kUnsetAmount;
    Amount command_post_health = kUnsetAmount;
    Fixed command_post_speed = kUnsetLength;
    Fixed command_post_sight = kUnsetLength;
    Amount storage_capacity = kUnsetAmount;      // of Materials and of fuel
    int production_queue_jobs = kUnsetCount;
    Amount unit_supply_start = kUnsetAmount;
    Amount unit_supply_capacity = kUnsetAmount;
    // Live mobile units a side may hold, commander included. Never above MAX_UNITS_PER_PLAYER.
    int unit_cap_per_player = kUnsetCount;
    // The Materials a returning ship pays for each unit of fuel it takes on.
    Amount naval_resupply_material_per_fuel = kUnsetAmount;
    // How many fighting ground vehicles one order brings, as a group that takes every order
    // together, unless the unit's data gives its own group_size.
    int ground_group_size = kUnsetCount;
};

// What orders reach, in metres.
struct OrderRules {
    Fixed return_stop_radius = kUnsetLength;
    Fixed takeoff_airfield_reach = kUnsetLength;
    Fixed defend_search_radius = kUnsetLength;
    Fixed defend_stand_distance = kUnsetLength;
    Fixed unit_build_standoff = kUnsetLength;
    Fixed structure_build_standoff_margin = kUnsetLength;
    Fixed build_arrival_distance = kUnsetLength;
    Fixed maximum_road_length = kUnsetLength;   // the longest road an engineer may be ordered to lay
};

struct FuelRules {
    Fixed depot_capture_radius = kUnsetLength;
    Amount depot_draw_per_tick = kUnsetAmount;
    Amount shipment_load = kUnsetAmount;
    Amount shipment_material_cost = kUnsetAmount;
    std::uint32_t shipment_estimate_ticks = kUnsetTicks;   // the HUD's figure before one sets out
    Fixed shipment_landing_radius = kUnsetLength;
};

struct PortRules {
    Fixed capture_radius = kUnsetLength;
    std::uint32_t hold_ticks = kUnsetTicks;
    Fixed berth_radius = kUnsetLength;
    Amount max_health = kUnsetAmount;
    Amount service_health = kUnsetAmount;       // a damaged port works again at this
    Amount repair_per_second = kUnsetAmount;    // for each of the owner's engineers at the quay
    Amount repair_material_per_health = kUnsetAmount;
};

struct PowerLineRules {
    Amount material_base = kUnsetAmount;
    Amount material_per_meter = kUnsetAmount;
    // A repair takes the base time and a second for every so many metres.
    int repair_base_seconds = kUnsetCount;
    int repair_meters_per_second = kUnsetCount;
};

struct PowerRules {
    Fixed work_radius = kUnsetLength;   // a unit takes, cuts or repairs a line or station this close
    PowerLineRules wood;
    PowerLineRules steel;
};

struct TransportRules {
    int airlift_seconds = kUnsetCount;
    int parachute_seconds = kUnsetCount;
    int departure_spacing_seconds = kUnsetCount;
    int max_inbound_forces = kUnsetCount;
    int road_speed = kUnsetCount;   // metres a second
    int rail_speed = kUnsetCount;
    Fixed route_road_width = kUnsetLength;
    Fixed paradrop_release_radius = kUnsetLength;
    Fixed paradrop_scatter = kUnsetLength;
    int max_paradrop_stick = kUnsetCount;
    Fixed sea_lane_clearance = kUnsetLength;
    int ship_capacity = kUnsetCount;
    std::uint32_t convoy_window_ticks = kUnsetTicks;
    // Metres a second, for a cargo aircraft or ship in transit that has no unit data of its own.
    int fallback_cargo_aircraft_speed = kUnsetCount;
    int fallback_cargo_ship_speed = kUnsetCount;
};

// The delivery a side with an airfield may call in.
struct ReinforcementRules {
    UnitType unit_type = static_cast<UnitType>(255);
    int unit_id = kUnsetCount;   // the same unit, as the data file gives it
    Amount material_cost = kUnsetAmount;
    std::uint32_t delivery_ticks = kUnsetTicks;
    Fixed deploy_egress = kUnsetLength;
    Fixed airfield_pick_reach = kUnsetLength;
};

struct AirRules {
    std::uint32_t runway_operation_ticks = kUnsetTicks;
    Fixed safe_return_distance_reserve = kUnsetLength;
    Fixed recon_station_radius = kUnsetLength;
    std::uint32_t recon_leg_ticks = kUnsetTicks;
    int recon_leg_meters = kUnsetCount;
    Fixed return_reserve_distance = kUnsetLength;
    int return_pattern_seconds = kUnsetCount;
    int return_reserve_seconds = kUnsetCount;
    int return_approach_speed = kUnsetCount;       // metres a second at most
    Amount return_reserve_factor = kUnsetAmount;   // the margin over the time home
    int ferry_ingress_offset_meters = kUnsetCount;
    // A plane with nothing to do circles: the radius is this many seconds of flight, held between
    // the two radii.
    int orbit_radius_seconds = kUnsetCount;
    Fixed orbit_radius_min = kUnsetLength;
    Fixed orbit_radius_max = kUnsetLength;
    // How near an airbase or a carrier an aircraft must be to use it.
    Fixed airbase_recovery_radius = kUnsetLength;
    Fixed carrier_recovery_radius = kUnsetLength;
};

struct WeaponRules {
    // A weapon reaches this altitude unless its unit data says otherwise.
    Fixed default_ceiling = kUnsetLength;
    // How long a shell flies at most: nominal. It expires one tick after it, a timing the user
    // chose to keep.
    std::uint32_t shell_flight_ticks = kUnsetTicks;
};

// What a unit prototype holds for the figures its data may leave out. A ground unit's data must
// give its steering; aircraft and ships hold these, and do not steer by them.
struct UnitDefaults {
    Fixed flight_altitude = kUnsetLength;    // an aircraft with no flight_altitude_m
    Fixed footprint_radius = kUnsetLength;
    Fixed steering_acceleration = kUnsetLength;
    Fixed steering_deceleration = kUnsetLength;
    Fixed steering_turn_rate = kUnsetLength;
    Fixed steering_turn_rate_at_speed = kUnsetLength;
    Fixed steering_minimum_turn_radius = kUnsetLength;
    Fixed steering_max_reverse_speed = kUnsetLength;
    // One authored angle, kept as radians and as a binary angle, each from the data's figure.
    Fixed steering_reverse_preference_threshold = kUnsetLength;
    mow::sim::Angle steering_reverse_preference_angle;
    Fixed steering_response = kUnsetLength;
    Fixed steering_maneuver_turn_rate = kUnsetLength;
    bool steering_can_pivot_turn = false;
};

struct ControlPointRules {
    int capture_seconds_per_unit = kUnsetCount;   // one unit takes a neutral point in about this long
};

struct SightRules {
    std::uint32_t refresh_ticks = kUnsetTicks;
    // A ground target shows if this much of it clears the crest in front of it.
    Fixed target_height = kUnsetLength;
    std::uint32_t sighting_memory_ticks = kUnsetTicks;
    // A friendly unit this close that can see the spot has checked it.
    Fixed sighting_checked_radius = kUnsetLength;
};

// Ground movement. Chassis speed and steering are each unit's own (unit_faction_stats.json).
struct MovementRules {
    Fixed arrival_radius = kUnsetLength;
    Fixed minimum_formation_spacing = kUnsetLength;
    Fixed maximum_formation_spacing = kUnsetLength;
    // Formation slots are at least this many hull lengths apart.
    Fixed formation_hull_spacing = kUnsetLength;
    // On long moves away from the enemy, ground units march at road speed, and wear the ground
    // less by a share that is its own figure.
    Fixed road_march_speed_multiplier = kUnsetLength;
    Fixed road_march_wear_share = kUnsetLength;
    Fixed road_march_minimum_distance = kUnsetLength;
    // An enemy within two of these cells keeps a unit from marching.
    int contact_cell_meters = kUnsetCount;
    std::uint32_t contact_refresh_ticks = kUnsetTicks;
    // A vehicle that cannot pivot keeps this share of its speed through a sharp turn, and never
    // slows below the least speed to fit one.
    Fixed turn_crawl_speed_share = kUnsetLength;
    Fixed minimum_turning_speed = kUnsetLength;
    // Separation. Overlapping hulls are pushed apart by this fraction of their overlap each tick,
    // at most the push limit per unit per tick. Units within the contact slack of hull contact
    // count as touching for crowded arrival: a unit stops when a touching unit occupies its
    // destination, or when it is within the crowded-arrival distance of it and touches a unit that
    // has already stopped after a move to the same spot.
    Fixed separation_resolve_fraction = kUnsetLength;
    Fixed separation_max_push = kUnsetLength;
    // A bounded set of pairs is resolved for each body each tick.
    int separation_max_neighbors = kUnsetCount;
    Fixed separation_contact_slack = kUnsetLength;
    Fixed crowded_arrival_distance = kUnsetLength;
    // A unit is on a destination when its centre is within this fraction of the two hulls'
    // contact distance of it.
    Fixed separation_on_spot_fraction = kUnsetLength;
    // The share of a push a moving unit takes when it meets a stopped one.
    Fixed separation_mover_share = kUnsetLength;
    // Making room. A stopped unit that a neighbour overlaps by more than (1 - yield overlap) of
    // contact drives to a free spot instead of being slid: the neighbour that has stopped gives
    // way to one still moving, and of two stopped units the higher id gives way. At most so many
    // new yields start each tick. A yielding unit gives up after yield_max_ticks and then waits
    // the cooldown. Spots are looked for on rings around the neighbour, starting just clear of it
    // and moving out one hull radius at a time; the cheapest clear spot wins, counting distance,
    // turn, and a penalty for reversing. Only when no spot is clear, and for two moving units
    // overlapping deeper than the deep fraction, are hulls pushed apart.
    Fixed yield_overlap_fraction = kUnsetLength;
    Fixed separation_deep_fraction = kUnsetLength;
    int yield_max_per_tick = kUnsetCount;
    int yield_retry_ticks = kUnsetCount;
    int yield_max_ticks = kUnsetCount;
    int yield_cooldown_ticks = kUnsetCount;
    int yield_directions = kUnsetCount;
    int yield_rings = kUnsetCount;
    Fixed yield_margin = kUnsetLength;
    // A unit that stepped aside drives back once its spot is clear, and gives up waiting after
    // this many ticks.
    int yield_return_wait_ticks = kUnsetCount;
    Fixed yield_home_arrival = kUnsetLength;
    // A unit within this of the spot it was last sent to counts that spot as home.
    Fixed yield_goal_snap = kUnsetLength;
    Fixed yield_turn_penalty = kUnsetLength;      // metres, for a half turn
    Fixed yield_reverse_penalty = kUnsetLength;
};

// The AI's thresholds, alike for every style and difficulty (those are ai_doctrines.json). The
// AI pays the same prices and obeys the same rules as a player.
struct AIThresholds {
    // The search area is cut into square sectors; one not looked at for this long is worth
    // another flight.
    Fixed sector_size = kUnsetLength;
    std::uint32_t sector_stale_ticks = kUnsetTicks;
    // A wave searches in groups; a group that has not reached its sector after so many legs is
    // sent to another.
    std::uint32_t sweep_leg_ticks = kUnsetTicks;
    int sweep_overdue_legs = kUnsetCount;
    int sweep_group_size = kUnsetCount;
    // The opening belongs to the airfield; port repairs wait this long.
    std::uint32_t port_opening_ticks = kUnsetTicks;
    std::uint32_t repair_order_spacing_ticks = kUnsetTicks;
    std::uint32_t paradrop_spacing_ticks = kUnsetTicks;
    std::uint32_t fuel_order_spacing_ticks = kUnsetTicks;
    std::uint32_t airfield_retry_ticks = kUnsetTicks;
    // A member of the port squad farther than this from its port is sent there again.
    Fixed port_squad_reach = kUnsetLength;
    int port_squad_size = kUnsetCount;
    int port_squad_spare_army = kUnsetCount;
    // A port held by someone counts as this much farther than a neutral one.
    Fixed held_port_penalty = kUnsetLength;
    // A port healthier than this share of full is left alone; the engineer is at work within this
    // share of the capture radius.
    Amount port_repair_below_share = kUnsetAmount;
    Amount port_repair_arrive_share = kUnsetAmount;
    // An enemy this close to home (or to the unit's own place) is dealt with first.
    Fixed base_threat_radius = kUnsetLength;
    // A unit opens fire from this share of the shorter of its weapon's range and its sight.
    Amount closing_range_share = kUnsetAmount;
    // The sea takes orders once the air queue is within this many of full.
    int air_queue_headroom = kUnsetCount;
    // A scout is dropped this far from a contact, one at least this far from home.
    Fixed paradrop_offset = kUnsetLength;
    Fixed paradrop_minimum_advance = kUnsetLength;
    // Below this fuel the AI asks for a shipment and looks to depots before Materials sites.
    Amount low_fuel = kUnsetAmount;
    // The search for airfield ground: rings out from the command post.
    Fixed airfield_ring_step = kUnsetLength;
    Fixed airfield_farthest_ring = kUnsetLength;
    Fixed airfield_post_clearance = kUnsetLength;
    int army_group_size = kUnsetCount;
    // With nothing in sight, units walk the corners of a square about the objective.
    Fixed objective_patrol_offset = kUnsetLength;
    std::uint32_t objective_corner_ticks = kUnsetTicks;
};

// What each kind of installation reports about itself. No rule of a match reads these yet.
struct InstallationBonusRules {
    Amount command_post_production = kUnsetAmount;
    Amount command_post_defense = kUnsetAmount;
    Fixed command_post_view_range_bonus = kUnsetLength;
    Amount forward_base_production = kUnsetAmount;
    Amount forward_base_defense = kUnsetAmount;
    Amount logistics_hub_production = kUnsetAmount;
    Amount defensive_battery_defense = kUnsetAmount;
};

// How fast a territory zone of each kind would be taken. No match makes a zone.
struct ZoneRateRules {
    Amount recon = kUnsetAmount;
    Amount seizure = kUnsetAmount;
    Amount secure = kUnsetAmount;
    Amount consolidation = kUnsetAmount;
    Amount establishment = kUnsetAmount;
    Amount other = kUnsetAmount;
};

// The body and gun of a unit made with no type (Simulation::create_unit): what a mod's unit
// starts from, and what tests and the debug bridge place.
struct UntypedUnitRules {
    Amount health = kUnsetAmount;
    Amount weapon_damage = kUnsetAmount;
    Fixed weapon_range = kUnsetLength;
    std::uint32_t weapon_reload_ticks = kUnsetTicks;
    Fixed weapon_projectile_speed = kUnsetLength;
    Fixed weapon_lead_bias = kUnsetLength;
    Fixed weapon_blast_radius = kUnsetLength;
};

// The native skirmish's airfield and harbour (src/content/skirmish.cpp).
struct NativeSkirmishRules {
    int runway_capacity = kUnsetCount;
    int refuel_rate = kUnsetCount;
    int rearm_rate = kUnsetCount;
    Amount airbase_fuel = kUnsetAmount;
    Amount airbase_munitions = kUnsetAmount;
    Fixed naval_recovery_radius = kUnsetLength;
};

struct BalanceRules {
    StructureRules structures;
    ForwardBaseRules forward_base;
    EconomyRules economy;
    OrderRules orders;
    FuelRules fuel;
    PortRules ports;
    PowerRules power;
    TransportRules transport;
    ReinforcementRules reinforcement;
    AirRules air;
    WeaponRules weapons;
    UnitDefaults unit_defaults;
    ControlPointRules control_points;
    SightRules sight;
    MovementRules movement;
    AIThresholds ai;
    InstallationBonusRules installations;
    ZoneRateRules zone_progress_rates;
    UntypedUnitRules untyped_unit;
    NativeSkirmishRules native_skirmish;
};

// The figures of this process, taken from the definition source when a rule first needs them and
// then kept (data/definition_source.hpp). Throws std::runtime_error when the source has none, or
// gives a set balance_rules_fault refuses.
const BalanceRules& balance_rules();
// Empty when every figure is set and inside its limits, else the first fault, naming the figure.
std::string balance_rules_fault(const BalanceRules& rules);

// --- The list of the figures ---------------------------------------------------------------------
//
// A visitor has: group(name, body), which runs body for the figures under `name`;
// length(name, Fixed&, low, high); amount(name, Amount&, low, high);
// ticks(name, uint32_t&, low, high), a time the data gives in seconds and the rules hold in ticks;
// count(name, int&, low, high); unit(name, int& id, UnitType&); flag(name, bool&);
// angle(name, Fixed& radians, mow::sim::Angle&, low, high).

namespace balance_limits {
inline Fixed none() { return Fixed::zero(); }
inline Fixed some() { return Fixed::from_ratio(1, 1000); }
inline Fixed one() { return Fixed::one(); }
inline Fixed whole(std::int64_t value) { return Fixed::from_int(value); }
inline Amount no_amount() { return Amount::zero(); }
inline Amount some_amount() { return Amount::from_raw(1); }
inline Amount most(std::int64_t value) { return Amount::from_int(value); }
// A day of match time, in ticks: no timer is longer.
inline constexpr std::uint32_t kLongestTicks = 20u * 86400u;
inline constexpr int kMostCount = 1000000;
}  // namespace balance_limits

template <class Rules, class Visitor>
void visit_site_rules(Rules& rules, Visitor& v) {
    namespace L = balance_limits;
    auto& [footprint_x, footprint_y, direct_slope, direct_height, earthworks_slope, earthworks_height,
           material_per_meter, fuel_per_meter] = rules;
    v.length("footprint_x_m", footprint_x, L::one(), L::whole(5000));
    v.length("footprint_y_m", footprint_y, L::one(), L::whole(5000));
    v.amount("direct_slope", direct_slope, L::no_amount(), L::most(100));
    v.length("direct_height_variation_m", direct_height, L::none(), L::whole(10000));
    v.amount("earthworks_slope", earthworks_slope, L::no_amount(), L::most(100));
    v.length("earthworks_height_variation_m", earthworks_height, L::none(), L::whole(10000));
    v.amount("earthworks_material_per_m", material_per_meter, L::no_amount(), L::most(100000));
    v.amount("earthworks_fuel_per_m", fuel_per_meter, L::no_amount(), L::most(100000));
}

template <class Rules, class Visitor>
void visit_structure_kind(Rules& rules, Visitor& v) {
    namespace L = balance_limits;
    auto& [metal_cost, build_ticks, view_range, eye_height, power_demand, site] = rules;
    v.amount("metal_cost", metal_cost, L::no_amount(), L::most(1000000));
    v.ticks("build_seconds", build_ticks, 1, L::kLongestTicks);
    v.length("view_range_m", view_range, L::none(), L::whole(40000));
    v.length("eye_height_m", eye_height, L::none(), L::whole(10000));
    v.amount("power_demand_mw", power_demand, L::no_amount(), L::most(100000));
    visit_site_rules(site, v);
}

template <class Rules, class Visitor>
void visit_structures(Rules& rules, Visitor& v) {
    namespace L = balance_limits;
    auto& [outpost, radar, airfield, floodlight, earthworks, observers, build_cells_per_nav_cell] = rules;
    v.group("forward_outpost", [&] { visit_structure_kind(outpost, v); });
    v.group("radar_mast", [&] { visit_structure_kind(radar, v); });
    v.group("airfield", [&] { visit_structure_kind(airfield, v); });
    v.group("floodlight", [&] { visit_structure_kind(floodlight, v); });
    v.group("earthworks", [&] {
        auto& [base_material, base_fuel, base_seconds, seconds_per_meter, longest_seconds] = earthworks;
        v.amount("base_material", base_material, L::no_amount(), L::most(1000000));
        v.amount("base_fuel", base_fuel, L::no_amount(), L::most(1000000));
        v.count("base_seconds", base_seconds, 1, 3600);
        v.count("seconds_per_m_of_depth", seconds_per_meter, 0, 3600);
        v.count("longest_seconds", longest_seconds, 1, 3600);
    });
    v.group("observers", [&] {
        auto& [post_x, post_y, post_view, post_eye, ground_eye, aircraft_eye] = observers;
        v.length("command_post_footprint_x_m", post_x, L::one(), L::whole(5000));
        v.length("command_post_footprint_y_m", post_y, L::one(), L::whole(5000));
        v.length("command_post_view_range_m", post_view, L::none(), L::whole(40000));
        v.length("command_post_eye_height_m", post_eye, L::none(), L::whole(10000));
        v.length("ground_eye_height_m", ground_eye, L::none(), L::whole(10000));
        v.length("aircraft_eye_height_m", aircraft_eye, L::none(), L::whole(40000));
    });
    v.count("build_cells_per_nav_cell", build_cells_per_nav_cell, 1, 64);
}

template <class Rules, class Visitor>
void visit_power_line(Rules& rules, Visitor& v) {
    namespace L = balance_limits;
    auto& [material_base, material_per_meter, repair_base_seconds, repair_meters_per_second] = rules;
    v.amount("material_base", material_base, L::no_amount(), L::most(1000000));
    v.amount("material_per_m", material_per_meter, L::no_amount(), L::most(10000));
    v.count("repair_base_seconds", repair_base_seconds, 1, 3600);
    v.count("repair_m_per_second", repair_meters_per_second, 1, 100000);
}

template <class Rules, class Visitor>
void visit_movement(Rules& rules, Visitor& v) {
    namespace L = balance_limits;
    auto& [arrival_radius, minimum_spacing, maximum_spacing, hull_spacing, march_speed, march_wear, march_distance,
           contact_cell, contact_refresh, turn_crawl, turning_speed, resolve_fraction, max_push, max_neighbors,
           contact_slack, crowded_arrival, on_spot, mover_share, yield_overlap, deep_fraction, yields_per_tick,
           yield_retry, yield_ticks, yield_cooldown, yield_directions, yield_rings, yield_margin, return_wait,
           home_arrival, goal_snap, turn_penalty, reverse_penalty] = rules;
    v.length("arrival_radius_m", arrival_radius, L::some(), L::whole(1000));
    v.length("minimum_formation_spacing_m", minimum_spacing, L::some(), L::whole(10000));
    v.length("maximum_formation_spacing_m", maximum_spacing, L::some(), L::whole(10000));
    v.length("formation_hull_spacing", hull_spacing, L::none(), L::whole(100));
    v.length("road_march_speed_multiplier", march_speed, L::some(), L::whole(100));
    v.length("road_march_wear_share", march_wear, L::none(), L::whole(100));
    v.length("road_march_minimum_distance_m", march_distance, L::none(), L::whole(100000));
    v.count("contact_cell_m", contact_cell, 10, 100000);
    v.ticks("contact_refresh_seconds", contact_refresh, 2, L::kLongestTicks);
    v.length("turn_crawl_speed_share", turn_crawl, L::none(), L::one());
    v.length("minimum_turning_speed_m_s", turning_speed, L::none(), L::whole(1000));
    v.length("separation_resolve_fraction", resolve_fraction, L::none(), L::one());
    v.length("separation_max_push_m", max_push, L::none(), L::whole(1000));
    v.count("separation_max_neighbors", max_neighbors, 1, 100000);
    v.length("separation_contact_slack", contact_slack, L::some(), L::whole(10));
    v.length("crowded_arrival_distance_m", crowded_arrival, L::none(), L::whole(10000));
    v.length("separation_on_spot_fraction", on_spot, L::none(), L::whole(10));
    v.length("separation_mover_share", mover_share, L::none(), L::one());
    v.length("yield_overlap_fraction", yield_overlap, L::none(), L::one());
    v.length("separation_deep_fraction", deep_fraction, L::none(), L::one());
    v.count("yield_max_per_tick", yields_per_tick, 0, 100000);
    v.count("yield_retry_ticks", yield_retry, 1, 255);
    v.count("yield_max_ticks", yield_ticks, 1, 65535);
    v.count("yield_cooldown_ticks", yield_cooldown, 0, 65535);
    v.count("yield_directions", yield_directions, 1, 360);
    v.count("yield_rings", yield_rings, 0, 100);
    v.length("yield_margin_m", yield_margin, L::none(), L::whole(1000));
    v.count("yield_return_wait_ticks", return_wait, 1, 65535);
    v.length("yield_home_arrival_m", home_arrival, L::some(), L::whole(1000));
    v.length("yield_goal_snap_m", goal_snap, L::none(), L::whole(1000));
    v.length("yield_turn_penalty_m", turn_penalty, L::none(), L::whole(10000));
    v.length("yield_reverse_penalty_m", reverse_penalty, L::none(), L::whole(10000));
}

template <class Rules, class Visitor>
void visit_ai_thresholds(Rules& rules, Visitor& v) {
    namespace L = balance_limits;
    auto& [sector_size, sector_stale, sweep_leg, sweep_overdue, sweep_group, port_opening, repair_spacing,
           paradrop_spacing, fuel_spacing, airfield_retry, squad_reach, squad_size, squad_spare, held_port,
           repair_below, repair_arrive, threat_radius, closing_share, air_headroom, drop_offset, drop_advance,
           low_fuel, ring_step, farthest_ring, post_clearance, group_size, patrol_offset, corner_ticks] = rules;
    v.length("sector_size_m", sector_size, L::whole(100), L::whole(100000));
    v.ticks("sector_stale_seconds", sector_stale, 0, L::kLongestTicks);
    v.ticks("sweep_leg_seconds", sweep_leg, 1, L::kLongestTicks);
    v.count("sweep_overdue_legs", sweep_overdue, 1, 1000);
    v.count("sweep_group_size", sweep_group, 1, 1000);
    v.ticks("port_opening_seconds", port_opening, 0, L::kLongestTicks);
    v.ticks("repair_order_spacing_seconds", repair_spacing, 0, L::kLongestTicks);
    v.ticks("paradrop_spacing_seconds", paradrop_spacing, 0, L::kLongestTicks);
    v.ticks("fuel_order_spacing_seconds", fuel_spacing, 0, L::kLongestTicks);
    v.ticks("airfield_retry_seconds", airfield_retry, 0, L::kLongestTicks);
    v.length("port_squad_reach_m", squad_reach, L::none(), L::whole(40000));
    v.count("port_squad_size", squad_size, 0, L::kMostCount);
    v.count("port_squad_spare_army", squad_spare, 0, L::kMostCount);
    v.length("held_port_penalty_m", held_port, L::none(), L::whole(100000));
    v.amount("port_repair_below_share", repair_below, L::no_amount(), Amount::one());
    v.amount("port_repair_arrive_share", repair_arrive, L::no_amount(), Amount::one());
    v.length("base_threat_radius_m", threat_radius, L::none(), L::whole(40000));
    v.amount("closing_range_share", closing_share, L::some_amount(), Amount::one());
    v.count("air_queue_headroom", air_headroom, 0, L::kMostCount);
    v.length("paradrop_offset_m", drop_offset, L::none(), L::whole(40000));
    v.length("paradrop_minimum_advance_m", drop_advance, L::none(), L::whole(100000));
    v.amount("low_fuel", low_fuel, L::no_amount(), L::most(1000000000));
    v.length("airfield_ring_step_m", ring_step, L::whole(10), L::whole(40000));
    v.length("airfield_farthest_ring_m", farthest_ring, L::none(), L::whole(40000));
    v.length("airfield_post_clearance_m", post_clearance, L::none(), L::whole(40000));
    v.count("army_group_size", group_size, 1, L::kMostCount);
    v.length("objective_patrol_offset_m", patrol_offset, L::none(), L::whole(40000));
    v.ticks("objective_corner_seconds", corner_ticks, 1, L::kLongestTicks);
}

template <class Rules, class Visitor>
void visit_unit_defaults(Rules& rules, Visitor& v) {
    namespace L = balance_limits;
    auto& [altitude, footprint, acceleration, deceleration, turn_rate, turn_rate_at_speed, turn_radius, reverse_speed,
           reverse_threshold, reverse_angle, response, maneuver_turn_rate, can_pivot] = rules;
    v.length("flight_altitude_m", altitude, L::some(), L::whole(100000));
    v.length("footprint_radius_m", footprint, Fixed::from_ratio(1, 2), L::whole(50));
    v.length("steering_acceleration", acceleration, L::some(), L::whole(1000));
    v.length("steering_deceleration", deceleration, L::some(), L::whole(1000));
    v.length("steering_turn_rate", turn_rate, L::some(), L::whole(100));
    v.length("steering_turn_rate_at_speed", turn_rate_at_speed, L::some(), L::whole(100));
    v.length("steering_minimum_turn_radius_m", turn_radius, L::some(), L::whole(1000));
    v.length("steering_max_reverse_speed", reverse_speed, L::none(), L::whole(1000));
    v.angle("steering_reverse_preference_threshold_rad", reverse_threshold, reverse_angle, L::some(), L::whole(7));
    v.length("steering_response", response, L::some(), L::whole(100));
    v.length("steering_maneuver_turn_rate", maneuver_turn_rate, L::none(), L::whole(100));
    v.flag("steering_can_pivot_turn", can_pivot);
}

template <class Rules, class Visitor>
void visit_figures(Rules& rules, Visitor& v) {
    namespace L = balance_limits;
    auto& [structures, forward_base, economy, orders, fuel, ports, power, transport, reinforcement, air, weapons,
           unit_defaults, control_points, sight, movement, ai, installations, zone_progress_rates, untyped_unit,
           native_skirmish] = rules;
    v.group("structures", [&] { visit_structures(structures, v); });
    v.group("forward_base", [&] {
        auto& [material_cost, fuel_cost, build_ticks, installation_radius] = forward_base;
        v.amount("material_cost", material_cost, L::no_amount(), L::most(1000000));
        v.amount("fuel_cost", fuel_cost, L::no_amount(), L::most(1000000));
        v.ticks("build_seconds", build_ticks, 1, L::kLongestTicks);
        v.length("installation_radius_m", installation_radius, L::none(), L::whole(10000));
    });
    v.group("economy", [&] {
        auto& [claim_radius, extractor_tolerance, capture_radius, extraction, post_health, post_speed, post_sight,
               storage_capacity, queue_jobs, supply_start, supply_capacity, unit_cap, resupply_material, ground_group] = economy;
        v.length("site_claim_radius_m", claim_radius, L::none(), L::whole(10000));
        v.length("extractor_tolerance_m", extractor_tolerance, L::none(), L::whole(10000));
        v.length("site_capture_radius_m", capture_radius, L::none(), L::whole(10000));
        v.amount("extraction_per_tick", extraction, L::no_amount(), L::most(1000000));
        v.amount("command_post_health", post_health, L::some_amount(), L::most(100000000));
        v.length("command_post_speed_m_s", post_speed, L::none(), L::whole(1000));
        v.length("command_post_sight_m", post_sight, L::none(), L::whole(40000));
        v.amount("storage_capacity", storage_capacity, L::no_amount(), L::most(1000000000));
        v.count("production_queue_jobs", queue_jobs, 1, 1000);
        v.amount("unit_supply_start", supply_start, L::no_amount(), L::most(1000000000));
        v.amount("unit_supply_capacity", supply_capacity, L::no_amount(), L::most(1000000000));
        v.count("unit_cap_per_player", unit_cap, 1, MAX_UNITS_PER_PLAYER);
        v.amount("naval_resupply_material_per_fuel", resupply_material, L::no_amount(), L::most(1000));
        v.count("ground_group_size", ground_group, 1, 16);
    });
    v.group("orders", [&] {
        auto& [return_stop, takeoff_reach, defend_search, defend_stand, unit_standoff, structure_margin,
               build_arrival, road_length] = orders;
        v.length("return_stop_radius_m", return_stop, L::none(), L::whole(10000));
        v.length("takeoff_airfield_reach_m", takeoff_reach, L::none(), L::whole(10000));
        v.length("defend_search_radius_m", defend_search, L::none(), L::whole(10000));
        v.length("defend_stand_distance_m", defend_stand, L::none(), L::whole(10000));
        v.length("unit_build_standoff_m", unit_standoff, L::none(), L::whole(1000));
        v.length("structure_build_standoff_margin_m", structure_margin, L::none(), L::whole(1000));
        v.length("build_arrival_distance_m", build_arrival, L::some(), L::whole(1000));
        v.length("maximum_road_length_m", road_length, L::some(), L::whole(100000));
    });
    v.group("fuel", [&] {
        auto& [capture_radius, draw, load, cost, estimate, landing_radius] = fuel;
        v.length("depot_capture_radius_m", capture_radius, L::none(), L::whole(10000));
        v.amount("depot_draw_per_tick", draw, L::no_amount(), L::most(1000000));
        v.amount("shipment_load", load, L::no_amount(), L::most(1000000000));
        v.amount("shipment_material_cost", cost, L::no_amount(), L::most(1000000000));
        v.ticks("shipment_estimate_seconds", estimate, 0, L::kLongestTicks);
        v.length("shipment_landing_radius_m", landing_radius, L::some(), L::whole(10000));
    });
    v.group("ports", [&] {
        auto& [capture_radius, hold, berth_radius, max_health, service_health, repair, repair_cost] = ports;
        v.length("capture_radius_m", capture_radius, L::none(), L::whole(10000));
        v.ticks("hold_seconds", hold, 1, L::kLongestTicks);
        v.length("berth_radius_m", berth_radius, L::some(), L::whole(10000));
        v.amount("max_health", max_health, L::some_amount(), L::most(100000000));
        v.amount("service_health", service_health, L::no_amount(), L::most(100000000));
        v.amount("repair_health_per_second", repair, L::no_amount(), L::most(100000000));
        v.amount("repair_material_per_health", repair_cost, L::no_amount(), L::most(10000));
    });
    v.group("power", [&] {
        auto& [work_radius, wood, steel] = power;
        v.length("work_radius_m", work_radius, L::none(), L::whole(10000));
        v.group("wood_line", [&] { visit_power_line(wood, v); });
        v.group("steel_line", [&] { visit_power_line(steel, v); });
    });
    v.group("transport", [&] {
        auto& [airlift, parachute, spacing, max_inbound, road_speed, rail_speed, road_width, release_radius, scatter,
               max_stick, lane_clearance, ship_capacity, convoy_window, fallback_air_speed,
               fallback_sea_speed] = transport;
        v.count("airlift_seconds", airlift, 0, 86400);
        v.count("parachute_seconds", parachute, 0, 3600);
        v.count("departure_spacing_seconds", spacing, 0, 3600);
        v.count("max_inbound_forces", max_inbound, 1, 10000);
        v.count("road_speed_m_s", road_speed, 1, 1000);
        v.count("rail_speed_m_s", rail_speed, 1, 1000);
        v.length("route_road_width_m", road_width, L::one(), L::whole(1000));
        v.length("paradrop_release_radius_m", release_radius, L::some(), L::whole(10000));
        v.length("paradrop_scatter_m", scatter, L::none(), L::whole(10000));
        // A stick's size rides in eight bits of the order.
        v.count("max_paradrop_stick", max_stick, 1, 255);
        v.length("sea_lane_clearance_m", lane_clearance, L::none(), L::whole(40000));
        v.count("ship_capacity", ship_capacity, 1, 10000);
        v.ticks("convoy_window_seconds", convoy_window, 0, L::kLongestTicks);
        v.count("fallback_cargo_aircraft_speed_m_s", fallback_air_speed, 1, 10000);
        v.count("fallback_cargo_ship_speed_m_s", fallback_sea_speed, 1, 10000);
    });
    v.group("reinforcement", [&] {
        auto& [unit_type, unit_id, material_cost, delivery, egress, pick_reach] = reinforcement;
        v.unit("unit_type_id", unit_id, unit_type);
        v.amount("material_cost", material_cost, L::no_amount(), L::most(1000000000));
        v.ticks("delivery_seconds", delivery, 1, L::kLongestTicks);
        v.length("deploy_egress_m", egress, L::none(), L::whole(40000));
        v.length("airfield_pick_reach_m", pick_reach, L::none(), L::whole(40000));
    });
    v.group("air", [&] {
        auto& [runway, safe_reserve, station_radius, leg_ticks, leg_meters, reserve_distance, pattern, reserve_seconds,
               approach_speed, reserve_factor, ingress, orbit_seconds, orbit_min, orbit_max, airbase_radius,
               carrier_radius] = air;
        v.ticks("runway_operation_seconds", runway, 1, L::kLongestTicks);
        v.length("safe_return_distance_reserve_m", safe_reserve, L::none(), L::whole(40000));
        v.length("recon_station_radius_m", station_radius, L::some(), L::whole(10000));
        v.ticks("recon_leg_seconds", leg_ticks, 1, L::kLongestTicks);
        v.count("recon_leg_m", leg_meters, 0, 40000);
        v.length("return_reserve_distance_m", reserve_distance, L::none(), L::whole(40000));
        v.count("return_pattern_seconds", pattern, 0, 3600);
        v.count("return_reserve_seconds", reserve_seconds, 0, 3600);
        v.count("return_approach_speed_m_s", approach_speed, 1, 10000);
        v.amount("return_reserve_factor", reserve_factor, L::no_amount(), L::most(100));
        v.count("ferry_ingress_offset_m", ingress, 0, 40000);
        v.count("orbit_radius_seconds_of_flight", orbit_seconds, 0, 3600);
        v.length("orbit_radius_min_m", orbit_min, L::one(), L::whole(40000));
        v.length("orbit_radius_max_m", orbit_max, L::one(), L::whole(40000));
        v.length("airbase_recovery_radius_m", airbase_radius, L::some(), L::whole(40000));
        v.length("carrier_recovery_radius_m", carrier_radius, L::some(), L::whole(40000));
    });
    v.group("weapons", [&] {
        auto& [ceiling, shell_ticks] = weapons;
        v.length("default_ceiling_m", ceiling, L::some(), L::whole(1000000));
        v.ticks("shell_flight_seconds", shell_ticks, 1, 72000);
    });
    v.group("unit_defaults", [&] { visit_unit_defaults(unit_defaults, v); });
    v.group("control_points", [&] {
        auto& [seconds_per_unit] = control_points;
        v.count("capture_seconds_per_unit", seconds_per_unit, 1, 3600);
    });
    v.group("sight", [&] {
        auto& [refresh, target_height, memory, checked_radius] = sight;
        v.ticks("refresh_seconds", refresh, 1, L::kLongestTicks);
        v.length("target_height_m", target_height, L::none(), L::whole(10000));
        v.ticks("sighting_memory_seconds", memory, 0, L::kLongestTicks);
        v.length("sighting_checked_radius_m", checked_radius, L::none(), L::whole(40000));
    });
    v.group("movement", [&] { visit_movement(movement, v); });
    v.group("ai", [&] { visit_ai_thresholds(ai, v); });
    v.group("installations", [&] {
        auto& [post_production, post_defense, post_view, base_production, base_defense, hub_production,
               battery_defense] = installations;
        v.amount("command_post_production_bonus", post_production, L::no_amount(), L::most(100));
        v.amount("command_post_defense_bonus", post_defense, L::no_amount(), L::most(100));
        v.length("command_post_view_range_bonus_m", post_view, L::none(), L::whole(40000));
        v.amount("forward_base_production_bonus", base_production, L::no_amount(), L::most(100));
        v.amount("forward_base_defense_bonus", base_defense, L::no_amount(), L::most(100));
        v.amount("logistics_hub_production_bonus", hub_production, L::no_amount(), L::most(100));
        v.amount("defensive_battery_defense_bonus", battery_defense, L::no_amount(), L::most(100));
    });
    v.group("zone_progress_rates", [&] {
        auto& [recon, seizure, secure, consolidation, establishment, other] = zone_progress_rates;
        v.amount("recon", recon, L::no_amount(), L::most(1000));
        v.amount("seizure", seizure, L::no_amount(), L::most(1000));
        v.amount("secure", secure, L::no_amount(), L::most(1000));
        v.amount("consolidation", consolidation, L::no_amount(), L::most(1000));
        v.amount("establishment", establishment, L::no_amount(), L::most(1000));
        v.amount("other", other, L::no_amount(), L::most(1000));
    });
    v.group("untyped_unit", [&] {
        auto& [health, damage, range, reload, shell_speed, lead_bias, blast] = untyped_unit;
        v.amount("health", health, L::some_amount(), L::most(100000000));
        v.amount("weapon_damage", damage, L::no_amount(), L::most(100000000));
        v.length("weapon_range_m", range, L::none(), L::whole(40000));
        v.ticks("weapon_reload_seconds", reload, 1, L::kLongestTicks);
        v.length("weapon_projectile_speed_m_s", shell_speed, L::none(), L::whole(100000));
        v.length("weapon_lead_bias", lead_bias, L::none(), L::whole(100));
        v.length("weapon_blast_radius_m", blast, L::none(), L::whole(10000));
    });
    v.group("native_skirmish", [&] {
        auto& [capacity, refuel, rearm, field_fuel, field_munitions, naval_radius] = native_skirmish;
        v.count("runway_capacity", capacity, 1, 1000);
        v.count("refuel_rate", refuel, 0, 1000000);
        v.count("rearm_rate", rearm, 0, 1000000);
        v.amount("airbase_fuel", field_fuel, L::no_amount(), L::most(1000000000));
        v.amount("airbase_munitions", field_munitions, L::no_amount(), L::most(1000000000));
        v.length("naval_recovery_radius_m", naval_radius, L::some(), L::whole(40000));
    });
}

}  // namespace rts
