// Component data as bytes (S13). Every component type is filled with distinct values in every
// field, written, read back and compared field by field, so a field the codec forgets shows up
// as a difference. Adding a field to a component means adding it to its codec in
// sim/src/simulation/component_state.cpp AND to fill()/same() below.
#include <functional>
#include <stdexcept>
#include <vector>

#include "content/file_host_io.hpp"
#include "content/scenario_loader.hpp"
#include "ecs/component_manager.hpp"
#include "ecs/components/airbase.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/carrier.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/harvester.hpp"
#include "ecs/components/intelligence.hpp"
#include "ecs/components/naval_vessel.hpp"
#include "ecs/components/off_road.hpp"
#include "ecs/components/recovery.hpp"
#include "ecs/components/recovery_facility.hpp"
#include "ecs/components/resources.hpp"
#include "simulation/component_state.hpp"
#include "simulation/ports.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

std::vector<uint8_t> bytes_of(const ComponentManager& components) {
    mow::sim::ByteWriter out;
    write_components(out, components);
    return out.data();
}

bool read_back(const std::vector<uint8_t>& bytes, ComponentManager& into) {
    mow::sim::ByteReader reader(bytes);
    return read_components(reader, into) && reader.remaining() == 0;
}

// Distinct, non-default values, so a field the codec skips reads back as something else.
float n(int k) { return 1.5f + static_cast<float>(k) * 0.25f; }

template<typename T> void fill(T&, int);
template<typename T> bool same(const T&, const T&);

#define SAME(f) (a.f == b.f)

template<> void fill(Position& c, int k) { c = {fx(n(k)), fx(n(k + 1)), fx(n(k + 2))}; }
template<> bool same(const Position& a, const Position& b) { return SAME(x) && SAME(y) && SAME(z); }

template<> void fill(Velocity& c, int k) { c = {fx(n(k)), fx(n(k + 1)), fx(n(k + 2))}; }
template<> bool same(const Velocity& a, const Velocity& b) { return SAME(x) && SAME(y) && SAME(z); }

template<> void fill(Health& c, int k) { c.current = to_amount(n(k)); c.max = to_amount(n(k + 1)); c.is_dead = true; }
template<> bool same(const Health& a, const Health& b) { return SAME(current) && SAME(max) && SAME(is_dead); }

template<> void fill(Material& c, int k) { c = {to_amount(n(k)), to_amount(n(k + 1)), to_amount(n(k + 2))}; }
template<> bool same(const Material& a, const Material& b) { return SAME(current) && SAME(max) && SAME(generation_rate); }

template<> void fill(Faction& c, int k) { c.faction_id = k == 3 ? FactionId::INDUSTRIAL_EXPERIMENTAL : FactionId::MASS_WARFARE; }
template<> bool same(const Faction& a, const Faction& b) { return SAME(faction_id); }

template<> void fill(Weapon& c, int k) {
    c.damage = to_amount(n(k)); c.range = to_fixed(n(k + 1)); c.reload_ticks = static_cast<uint32_t>(k + 600);
    c.projectile_speed = to_fixed(n(k + 4)); c.lead_bias = to_fixed(n(k + 5)); c.aoe_radius = to_fixed(n(k + 6));
    c.cooldown_ticks = static_cast<uint32_t>(k + 700);
    c.hits_ground = false; c.hits_air = true; c.max_target_altitude = to_fixed(n(k + 8));
}
template<> bool same(const Weapon& a, const Weapon& b) {
    return SAME(damage) && SAME(range) && SAME(reload_ticks) && SAME(projectile_speed) && SAME(lead_bias) &&
           SAME(aoe_radius) && SAME(cooldown_ticks) && SAME(hits_ground) && SAME(hits_air) && SAME(max_target_altitude);
}

template<> void fill(UnitData& c, int k) {
    c.speed = to_fixed(n(k)); c.view_range = to_fixed(n(k + 1)); c.unit_type = 7 + k;
    c.intel_range = to_fixed(n(k + 2)); c.flight_altitude = to_fixed(n(k + 3));
}
template<> bool same(const UnitData& a, const UnitData& b) {
    return SAME(speed) && SAME(view_range) && SAME(unit_type) && SAME(intel_range) && SAME(flight_altitude);
}

template<> void fill(GroundSteering& c, int k) {
    const auto angle = [](int j) { return mow::sim::Angle::from_raw(1000u + static_cast<std::uint32_t>(j) * 77u); };
    c.heading = angle(k); c.desired_heading = angle(k + 1); c.current_speed = fx(n(k + 2)); c.acceleration = fx(n(k + 3));
    c.deceleration = fx(n(k + 4)); c.turn_rate = fx(n(k + 5)); c.turn_rate_at_speed = fx(n(k + 6)); c.minimum_turn_radius = fx(n(k + 7));
    c.max_reverse_speed = fx(n(k + 8)); c.reverse_preference_threshold = fx(n(k + 9)); c.steering_response = fx(n(k + 10));
    c.reverse_preference_angle = angle(k + 9);
    c.maneuver_turn_rate = fx(n(k + 11)); c.can_pivot_turn = true; c.footprint_radius = fx(n(k + 12));
    c.has_settled_goal = true; c.settled_goal_x = fx(n(k + 13)); c.settled_goal_y = fx(n(k + 14));
    c.yielding = true; c.yield_ticks_left = 301; c.yield_cooldown = 302; c.yield_retry = 5;
    c.yield_home_valid = true; c.yield_home_x = fx(n(k + 15)); c.yield_home_y = fx(n(k + 16)); c.yield_home_wait = 303;
}
template<> bool same(const GroundSteering& a, const GroundSteering& b) {
    return SAME(heading) && SAME(desired_heading) && SAME(current_speed) && SAME(acceleration) && SAME(deceleration) &&
           SAME(turn_rate) && SAME(turn_rate_at_speed) && SAME(minimum_turn_radius) && SAME(max_reverse_speed) &&
           SAME(reverse_preference_threshold) && SAME(reverse_preference_angle) && SAME(steering_response) && SAME(maneuver_turn_rate) &&
           SAME(can_pivot_turn) && SAME(footprint_radius) && SAME(has_settled_goal) && SAME(settled_goal_x) &&
           SAME(settled_goal_y) && SAME(yielding) && SAME(yield_ticks_left) && SAME(yield_cooldown) && SAME(yield_retry) &&
           SAME(yield_home_valid) && SAME(yield_home_x) && SAME(yield_home_y) && SAME(yield_home_wait);
}

template<> void fill(Aircraft& c, int k) {
    c.x = fx(n(k)); c.y = fx(n(k + 1)); c.fuel = to_amount(n(k + 2)); c.max_fuel = to_amount(n(k + 3)); c.fuel_consumption_rate = to_amount(n(k + 4));
    c.material = to_amount(n(k + 5)); c.max_material = to_amount(n(k + 6)); c.material_consumption_rate = to_amount(n(k + 7));
    c.ammunition = to_amount(n(k + 8)); c.max_ammunition = to_amount(n(k + 9)); c.cruise_speed = to_fixed(n(k + 10)); c.airborne_ticks = static_cast<uint32_t>(n(k + 11));
    c.max_airborne_ticks = static_cast<uint32_t>(n(k + 12)); c.range = to_fixed(n(k + 13));
    c.status = Aircraft::Status::LANDING; c.mission = Aircraft::Mission::RECON; c.type = Aircraft::Type::VTOL;
    c.target_base = 41; c.closest_recovery_facility = 42;
    c.predicted_return_energy = to_amount(n(k + 14)); c.predicted_return_material = to_amount(n(k + 15)); c.predicted_return_time_ms = to_fixed(n(k + 16));
    c.safe_return = true; c.queue_slot = -3;
}
template<> bool same(const Aircraft& a, const Aircraft& b) {
    return SAME(x) && SAME(y) && SAME(fuel) && SAME(max_fuel) && SAME(fuel_consumption_rate) && SAME(material) &&
           SAME(max_material) && SAME(material_consumption_rate) && SAME(ammunition) && SAME(max_ammunition) &&
           SAME(cruise_speed) && SAME(airborne_ticks) && SAME(max_airborne_ticks) && SAME(range) && SAME(status) &&
           SAME(mission) && SAME(type) && SAME(target_base) && SAME(closest_recovery_facility) &&
           SAME(predicted_return_energy) && SAME(predicted_return_material) && SAME(predicted_return_time_ms) &&
           SAME(safe_return) && SAME(queue_slot);
}

void fill_airbase(Airbase& c, int k) {
    c.x = to_fixed(n(k)); c.y = to_fixed(n(k + 1)); c.runway_capacity = 3 + k; c.refuel_rate = 4 + k; c.rearm_rate = 5 + k;
    c.max_fuel = to_amount(n(k + 2)); c.current_fuel = to_amount(n(k + 3)); c.max_munitions = to_amount(n(k + 4)); c.current_munitions = to_amount(n(k + 5));
    c.runway_usable = true;
}
bool same_airbase(const Airbase& a, const Airbase& b) {
    return SAME(x) && SAME(y) && SAME(runway_capacity) && SAME(refuel_rate) && SAME(rearm_rate) && SAME(max_fuel) &&
           SAME(current_fuel) && SAME(max_munitions) && SAME(current_munitions) && SAME(runway_usable);
}
template<> void fill(Airbase& c, int k) { fill_airbase(c, k); }
template<> bool same(const Airbase& a, const Airbase& b) { return same_airbase(a, b); }

template<> void fill(Carrier& c, int k) {
    fill_airbase(c, k);
    c.tier = Carrier::Tier::T3_SUPER; c.speed = to_fixed(n(k + 6)); c.max_speed = to_fixed(n(k + 7));
    c.deck_capacity = 11; c.deck_occupancy = 12; c.launch_queue_size = 13;
}
template<> bool same(const Carrier& a, const Carrier& b) {
    return same_airbase(a, b) && SAME(tier) && SAME(speed) && SAME(max_speed) && SAME(deck_capacity) &&
           SAME(deck_occupancy) && SAME(launch_queue_size);
}

template<> void fill(NavalVessel& c, int k) { c.x = fx(n(k)); c.y = fx(n(k + 1)); c.fuel = to_amount(n(k + 2)); c.max_fuel = to_amount(n(k + 3)); c.fuel_consumption_rate = to_amount(n(k + 4)); c.is_stranded = true; }
template<> bool same(const NavalVessel& a, const NavalVessel& b) {
    return SAME(x) && SAME(y) && SAME(fuel) && SAME(max_fuel) && SAME(fuel_consumption_rate) && SAME(is_stranded);
}

template<> void fill(RecoveryFacility& c, int k) {
    c.x = to_fixed(n(k)); c.y = to_fixed(n(k + 1)); c.max_recovery_distance = to_fixed(n(k + 2));
    c.type = RecoveryFacility::Type::NAVAL_BASE; c.capabilities = 3;
}
template<> bool same(const RecoveryFacility& a, const RecoveryFacility& b) {
    return SAME(x) && SAME(y) && SAME(max_recovery_distance) && SAME(type) && SAME(capabilities);
}

template<> void fill(Recovered& c, int k) { c = {to_fixed(n(k)), to_fixed(n(k + 1)), to_amount(n(k + 2))}; }
template<> bool same(const Recovered& a, const Recovered& b) { return SAME(x) && SAME(y) && SAME(recovery_rate); }

template<> void fill(Intelligence& c, int k) {
    c.entity_id = 77; c.last_x = to_fixed(n(k)); c.last_y = to_fixed(n(k + 1)); c.last_seen_tick = 900 + k; c.fresh_ticks_left = 100u + static_cast<uint32_t>(k);
    c.confidence = Intelligence::Confidence::LOW; c.currently_observed = true;
}
template<> bool same(const Intelligence& a, const Intelligence& b) {
    return SAME(entity_id) && SAME(last_x) && SAME(last_y) && SAME(last_seen_tick) && SAME(fresh_ticks_left) &&
           SAME(confidence) && SAME(currently_observed);
}

template<> void fill(Harvester& c, int k) { c.node_id = 88; c.last_extraction_tick = 40u + static_cast<uint32_t>(k); c.current_amount = Amount::from_ratio(7 + k, 4); }
template<> bool same(const Harvester& a, const Harvester& b) { return SAME(node_id) && SAME(last_extraction_tick) && SAME(current_amount); }

template<> void fill(OffRoadWear& c, int k) { c.accumulated = Amount::from_ratio(9 + k, 8); c.distance_traveled = Fixed::from_int(30 + k); c.unit_type = UnitType::MASS_SWARM_TANK; }
template<> bool same(const OffRoadWear& a, const OffRoadWear& b) { return SAME(accumulated) && SAME(distance_traveled) && SAME(unit_type); }

template<> void fill(PortFacility& c, int k) { c.port_id = 19 + static_cast<uint32_t>(k); }
template<> bool same(const PortFacility& a, const PortFacility& b) { return SAME(port_id); }

// One entity holding exactly one component of type T, through a write and a read.
template<typename T>
void round_trips_every_field(const char* name) {
    T original{};
    fill(original, 3);
    ComponentManager before;
    before.add_component<T>(5, original);
    const auto written = bytes_of(before);
    ComponentManager after;
    check(read_back(written, after), name);
    const T* restored = after.get_component<T>(5);
    check(restored != nullptr, name);
    check(same(original, *restored), name);
    check(bytes_of(after) == written, name);
    // And a different value gives different bytes (the field is really in the bytes).
    T other{};
    fill(other, 9);
    ComponentManager changed;
    changed.add_component<T>(5, other);
    check(bytes_of(changed) != written, name);
}
}  // namespace

TEST(every_component_type_round_trips_with_every_field) {
    round_trips_every_field<Position>("Position");
    round_trips_every_field<Velocity>("Velocity");
    round_trips_every_field<Health>("Health");
    round_trips_every_field<Material>("Material");
    round_trips_every_field<Faction>("Faction");
    round_trips_every_field<Weapon>("Weapon");
    round_trips_every_field<UnitData>("UnitData");
    round_trips_every_field<GroundSteering>("GroundSteering");
    round_trips_every_field<Aircraft>("Aircraft");
    round_trips_every_field<Airbase>("Airbase");
    round_trips_every_field<Carrier>("Carrier");
    round_trips_every_field<NavalVessel>("NavalVessel");
    round_trips_every_field<RecoveryFacility>("RecoveryFacility");
    round_trips_every_field<Recovered>("Recovered");
    round_trips_every_field<Intelligence>("Intelligence");
    round_trips_every_field<Harvester>("Harvester");
    round_trips_every_field<OffRoadWear>("OffRoadWear");
    round_trips_every_field<PortFacility>("PortFacility");
}

TEST(entities_are_written_in_id_order_whatever_order_they_were_added_in) {
    Position a{}, b{};
    fill(a, 1);
    fill(b, 2);
    ComponentManager ascending, descending;
    ascending.add_component<Position>(3, a);
    ascending.add_component<Position>(900000, b);
    descending.add_component<Position>(900000, b);
    descending.add_component<Position>(3, a);
    check(bytes_of(ascending) == bytes_of(descending), "the bytes do not remember the order of insertion");
}

TEST(which_components_an_entity_has_is_written_by_position_not_by_runtime_type_id) {
    // The runtime ids are handed out as types are first used, which differs between runs, so the
    // wire mask must not be that. A Faction-only entity is bit 4 and a Velocity-only entity bit 1.
    ComponentManager only_faction, only_velocity;
    Faction f{};
    fill(f, 0);
    Velocity v{};
    fill(v, 0);
    only_faction.add_component<Faction>(1, f);
    only_velocity.add_component<Velocity>(1, v);
    const auto faction_bytes = bytes_of(only_faction);
    const auto velocity_bytes = bytes_of(only_velocity);
    check(faction_bytes[4 + 4] == (1u << 4) && velocity_bytes[4 + 4] == (1u << 1), "the mask is the position in the fixed order");
}

TEST(a_component_buffer_that_is_short_or_hostile_is_refused_and_leaves_nothing) {
    Position p{};
    fill(p, 1);
    Health h{};
    fill(h, 1);
    ComponentManager source;
    source.add_component<Position>(1, p);
    source.add_component<Health>(1, h);
    source.add_component<Position>(2, p);
    const auto good = bytes_of(source);
    for (size_t length = 0; length < good.size(); ++length) {
        ComponentManager target;
        target.add_component<Position>(9, p);
        const std::vector<uint8_t> cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(length));
        check(!read_back(cut, target), "a truncated buffer is refused");
        check(target.all_entities().empty(), "and nothing half-read is left behind");
    }
    auto unknown_bit = good;
    unknown_bit[8 + 3] = 0x80;  // a component this build does not have
    ComponentManager a;
    check(!read_back(unknown_bit, a), "a component this build does not know is refused");
    auto out_of_order = good;
    out_of_order[4] = 9;  // the first entity now has a larger id than the second
    ComponentManager b;
    check(!read_back(out_of_order, b), "entities out of order are refused");
    ComponentManager c;
    Aircraft plane{};
    fill(plane, 1);
    c.add_component<Aircraft>(1, plane);
    auto bad_enum = bytes_of(c);
    // Status follows two 4-byte values (the airborne ticks and their limit) and twelve 8-byte ones
    // (the place, the supplies, cruise speed and range), after id(4) mask(4) count(4).
    constexpr size_t kStatusAt = 12 + 2 * 4 + 12 * 8;
    check(bad_enum.size() > kStatusAt && bad_enum[kStatusAt] == static_cast<uint8_t>(plane.status), "the byte changed is the status");
    bad_enum[kStatusAt] = 200;
    ComponentManager d;
    check(!read_back(bad_enum, d), "an enum value that names nothing is refused");
    ComponentManager e;
    check(!read_back({0xFF, 0xFF, 0xFF, 0xFF}, e), "a count larger than the buffer is refused");
}

TEST(every_component_in_a_real_match_is_covered_by_the_writer) {
    content::install_file_host_io();
    ScenarioDefinition definition;
    check(content::load_scenario("data/scenarios/broken_strait/scenario.json", definition).empty(), "scenario loads");
    definition.layout.present = false;
    Simulation s;
    check(s.build_world(definition).empty(), "world builds");
    for (int tick = 0; tick < 400; ++tick) s.step();
    check(unserialized_component_mask(s.component_manager()) == 0,
          "no entity holds a component the writer does not know (add it to component_state.cpp)");
    check(!s.component_manager().all_entities().empty(), "and there are components to cover");
    // The whole-state hash sees a component change.
    const uint64_t before = s.full_state_hash();
    const auto ids = s.component_manager().entities_with<Health>();
    check(!ids.empty(), "units have health");
    s.component_manager().get_component<Health>(ids.front())->current += to_amount(1.0f);
    check(s.full_state_hash() != before, "a change to a component changes the full-state hash");
}
