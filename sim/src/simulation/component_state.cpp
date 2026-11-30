#include "simulation/component_state.hpp"

#include <type_traits>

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
#include "ecs/components/weapon.hpp"
#include "simulation/ports.hpp"
#include "spatial/spatial_grid.hpp"
#include "util/state_io.hpp"

namespace rts {

namespace {

using mow::sim::ByteReader;
using mow::sim::ByteWriter;
using state_io::get_fixed;
using state_io::put_fixed;
using state_io::get_amount;
using state_io::put_amount;

// FactionId has three values today (see factions.hpp).
constexpr uint8_t kFactionCount = 3;

// An enum travels as one byte and is refused on the way back in if it names nothing.
template<typename E>
bool read_enum(ByteReader& in, E& value, uint8_t count) {
    const uint8_t raw = in.u8();
    if (raw >= count) return false;
    value = static_cast<E>(raw);
    return true;
}

// One codec per component: write() lists the fields in order, read() reads them back in the
// same order and returns false when a value is not allowed. Adding a field to a component
// means adding it here, and test_component_state.cpp fails until it is.
template<typename T> struct Codec;

template<> struct Codec<Position> {
    static void write(ByteWriter& out, const Position& c) { put_fixed(out, c.x); put_fixed(out, c.y); put_fixed(out, c.z); }
    static bool read(ByteReader& in, Position& c) { c.x = get_fixed(in); c.y = get_fixed(in); c.z = get_fixed(in); return in.ok(); }
};

template<> struct Codec<Velocity> {
    static void write(ByteWriter& out, const Velocity& c) { put_fixed(out, c.x); put_fixed(out, c.y); put_fixed(out, c.z); }
    static bool read(ByteReader& in, Velocity& c) { c.x = get_fixed(in); c.y = get_fixed(in); c.z = get_fixed(in); return in.ok(); }
};

template<> struct Codec<Health> {
    static void write(ByteWriter& out, const Health& c) { put_amount(out, c.current); put_amount(out, c.max); out.boolean(c.is_dead); }
    static bool read(ByteReader& in, Health& c) { c.current = get_amount(in); c.max = get_amount(in); c.is_dead = in.boolean(); return in.ok(); }
};

template<> struct Codec<Material> {
    static void write(ByteWriter& out, const Material& c) { put_amount(out, c.current); put_amount(out, c.max); put_amount(out, c.generation_rate); }
    static bool read(ByteReader& in, Material& c) { c.current = get_amount(in); c.max = get_amount(in); c.generation_rate = get_amount(in); return in.ok(); }
};

template<> struct Codec<Faction> {
    static void write(ByteWriter& out, const Faction& c) { out.u8(static_cast<uint8_t>(c.faction_id)); }
    static bool read(ByteReader& in, Faction& c) { return read_enum(in, c.faction_id, kFactionCount) && in.ok(); }
};

template<> struct Codec<Weapon> {
    static void write(ByteWriter& out, const Weapon& c) {
        put_amount(out, c.damage); put_fixed(out, c.range); out.u32(c.reload_ticks);
        put_fixed(out, c.projectile_speed); put_fixed(out, c.lead_bias); put_fixed(out, c.aoe_radius);
        out.u32(c.cooldown_ticks);
        out.boolean(c.hits_ground); out.boolean(c.hits_air);
        put_fixed(out, c.max_target_altitude);
    }
    static bool read(ByteReader& in, Weapon& c) {
        c.damage = get_amount(in); c.range = get_fixed(in); c.reload_ticks = in.u32();
        c.projectile_speed = get_fixed(in); c.lead_bias = get_fixed(in); c.aoe_radius = get_fixed(in);
        c.cooldown_ticks = in.u32();
        c.hits_ground = in.boolean(); c.hits_air = in.boolean();
        c.max_target_altitude = get_fixed(in);
        return in.ok();
    }
};

template<> struct Codec<UnitData> {
    static void write(ByteWriter& out, const UnitData& c) {
        put_fixed(out, c.speed); put_fixed(out, c.view_range); out.i32(c.unit_type);
        put_fixed(out, c.intel_range); put_fixed(out, c.flight_altitude);
    }
    static bool read(ByteReader& in, UnitData& c) {
        c.speed = get_fixed(in); c.view_range = get_fixed(in); c.unit_type = in.i32();
        c.intel_range = get_fixed(in); c.flight_altitude = get_fixed(in);
        return in.ok();
    }
};

template<> struct Codec<GroundSteering> {
    static void write(ByteWriter& out, const GroundSteering& c) {
        out.u32(c.heading.turn32); out.u32(c.desired_heading.turn32); put_fixed(out, c.current_speed);
        put_fixed(out, c.acceleration); put_fixed(out, c.deceleration);
        put_fixed(out, c.turn_rate); put_fixed(out, c.turn_rate_at_speed); put_fixed(out, c.minimum_turn_radius);
        put_fixed(out, c.max_reverse_speed); put_fixed(out, c.reverse_preference_threshold);
        out.u32(c.reverse_preference_angle.turn32);
        put_fixed(out, c.steering_response); put_fixed(out, c.maneuver_turn_rate);
        out.boolean(c.can_pivot_turn);
        put_fixed(out, c.footprint_radius);
        out.boolean(c.has_settled_goal); put_fixed(out, c.settled_goal_x); put_fixed(out, c.settled_goal_y);
        out.boolean(c.yielding); out.u16(c.yield_ticks_left); out.u16(c.yield_cooldown); out.u8(c.yield_retry);
        out.boolean(c.yield_home_valid); put_fixed(out, c.yield_home_x); put_fixed(out, c.yield_home_y);
        out.u16(c.yield_home_wait);
    }
    static bool read(ByteReader& in, GroundSteering& c) {
        c.heading = mow::sim::Angle::from_raw(in.u32()); c.desired_heading = mow::sim::Angle::from_raw(in.u32());
        c.current_speed = get_fixed(in);
        c.acceleration = get_fixed(in); c.deceleration = get_fixed(in);
        c.turn_rate = get_fixed(in); c.turn_rate_at_speed = get_fixed(in); c.minimum_turn_radius = get_fixed(in);
        c.max_reverse_speed = get_fixed(in); c.reverse_preference_threshold = get_fixed(in);
        c.reverse_preference_angle = mow::sim::Angle::from_raw(in.u32());
        c.steering_response = get_fixed(in); c.maneuver_turn_rate = get_fixed(in);
        c.can_pivot_turn = in.boolean();
        c.footprint_radius = get_fixed(in);
        c.has_settled_goal = in.boolean(); c.settled_goal_x = get_fixed(in); c.settled_goal_y = get_fixed(in);
        c.yielding = in.boolean(); c.yield_ticks_left = in.u16(); c.yield_cooldown = in.u16(); c.yield_retry = in.u8();
        c.yield_home_valid = in.boolean(); c.yield_home_x = get_fixed(in); c.yield_home_y = get_fixed(in);
        c.yield_home_wait = in.u16();
        return in.ok();
    }
};

template<> struct Codec<Aircraft> {
    static void write(ByteWriter& out, const Aircraft& c) {
        put_fixed(out, c.x); put_fixed(out, c.y);
        put_amount(out, c.fuel); put_amount(out, c.max_fuel); put_amount(out, c.fuel_consumption_rate);
        put_amount(out, c.material); put_amount(out, c.max_material); put_amount(out, c.material_consumption_rate);
        put_amount(out, c.ammunition); put_amount(out, c.max_ammunition);
        put_fixed(out, c.cruise_speed); out.u32(c.airborne_ticks); out.u32(c.max_airborne_ticks);
        put_fixed(out, c.range);
        out.u8(static_cast<uint8_t>(c.status)); out.u8(static_cast<uint8_t>(c.mission)); out.u8(static_cast<uint8_t>(c.type));
        out.u32(c.target_base); out.u32(c.closest_recovery_facility);
        put_amount(out, c.predicted_return_energy); put_amount(out, c.predicted_return_material);
        state_io::put_optional_fixed(out, c.predicted_return_time_ms);
        out.boolean(c.safe_return);
        out.i32(c.queue_slot);
    }
    static bool read(ByteReader& in, Aircraft& c) {
        c.x = get_fixed(in); c.y = get_fixed(in);
        c.fuel = get_amount(in); c.max_fuel = get_amount(in); c.fuel_consumption_rate = get_amount(in);
        c.material = get_amount(in); c.max_material = get_amount(in); c.material_consumption_rate = get_amount(in);
        c.ammunition = get_amount(in); c.max_ammunition = get_amount(in);
        c.cruise_speed = get_fixed(in); c.airborne_ticks = in.u32(); c.max_airborne_ticks = in.u32();
        c.range = get_fixed(in);
        if (!read_enum(in, c.status, 9) || !read_enum(in, c.mission, 4) || !read_enum(in, c.type, 2)) return false;
        c.target_base = in.u32(); c.closest_recovery_facility = in.u32();
        c.predicted_return_energy = get_amount(in); c.predicted_return_material = get_amount(in);
        c.predicted_return_time_ms = state_io::get_optional_fixed(in);
        c.safe_return = in.boolean();
        c.queue_slot = in.i32();
        return in.ok();
    }
};

void write_airbase(ByteWriter& out, const Airbase& c) {
    put_fixed(out, c.x); put_fixed(out, c.y);
    out.i32(c.runway_capacity); out.i32(c.refuel_rate); out.i32(c.rearm_rate);
    put_amount(out, c.max_fuel); put_amount(out, c.current_fuel);
    put_amount(out, c.max_munitions); put_amount(out, c.current_munitions);
    out.boolean(c.runway_usable);
}

void read_airbase(ByteReader& in, Airbase& c) {
    c.x = get_fixed(in); c.y = get_fixed(in);
    c.runway_capacity = in.i32(); c.refuel_rate = in.i32(); c.rearm_rate = in.i32();
    c.max_fuel = get_amount(in); c.current_fuel = get_amount(in);
    c.max_munitions = get_amount(in); c.current_munitions = get_amount(in);
    c.runway_usable = in.boolean();
}

template<> struct Codec<Airbase> {
    static void write(ByteWriter& out, const Airbase& c) { write_airbase(out, c); }
    static bool read(ByteReader& in, Airbase& c) { read_airbase(in, c); return in.ok(); }
};

template<> struct Codec<Carrier> {
    static void write(ByteWriter& out, const Carrier& c) {
        write_airbase(out, c);
        out.u8(static_cast<uint8_t>(c.tier));
        put_fixed(out, c.speed); put_fixed(out, c.max_speed);
        out.i32(c.deck_capacity); out.i32(c.deck_occupancy); out.i32(c.launch_queue_size);
    }
    static bool read(ByteReader& in, Carrier& c) {
        read_airbase(in, c);
        if (!read_enum(in, c.tier, 4)) return false;
        c.speed = get_fixed(in); c.max_speed = get_fixed(in);
        c.deck_capacity = in.i32(); c.deck_occupancy = in.i32(); c.launch_queue_size = in.i32();
        return in.ok();
    }
};

template<> struct Codec<NavalVessel> {
    static void write(ByteWriter& out, const NavalVessel& c) {
        put_fixed(out, c.x); put_fixed(out, c.y);
        put_amount(out, c.fuel); put_amount(out, c.max_fuel); put_amount(out, c.fuel_consumption_rate);
        out.boolean(c.is_stranded);
    }
    static bool read(ByteReader& in, NavalVessel& c) {
        c.x = get_fixed(in); c.y = get_fixed(in);
        c.fuel = get_amount(in); c.max_fuel = get_amount(in); c.fuel_consumption_rate = get_amount(in);
        c.is_stranded = in.boolean();
        return in.ok();
    }
};

template<> struct Codec<RecoveryFacility> {
    static void write(ByteWriter& out, const RecoveryFacility& c) {
        put_fixed(out, c.x); put_fixed(out, c.y); put_fixed(out, c.max_recovery_distance);
        out.u8(static_cast<uint8_t>(c.type)); out.u8(c.capabilities);
    }
    static bool read(ByteReader& in, RecoveryFacility& c) {
        c.x = get_fixed(in); c.y = get_fixed(in); c.max_recovery_distance = get_fixed(in);
        if (!read_enum(in, c.type, 3)) return false;
        c.capabilities = in.u8();
        return in.ok();
    }
};

template<> struct Codec<Recovered> {
    static void write(ByteWriter& out, const Recovered& c) { put_fixed(out, c.x); put_fixed(out, c.y); put_amount(out, c.recovery_rate); }
    static bool read(ByteReader& in, Recovered& c) { c.x = get_fixed(in); c.y = get_fixed(in); c.recovery_rate = get_amount(in); return in.ok(); }
};

template<> struct Codec<Intelligence> {
    static void write(ByteWriter& out, const Intelligence& c) {
        out.u32(c.entity_id); put_fixed(out, c.last_x); put_fixed(out, c.last_y);
        out.u32(c.last_seen_tick); out.u32(c.fresh_ticks_left);
        out.u8(static_cast<uint8_t>(c.saved_confidence())); out.boolean(c.currently_observed);
    }
    static bool read(ByteReader& in, Intelligence& c) {
        c.entity_id = in.u32(); c.last_x = get_fixed(in); c.last_y = get_fixed(in);
        c.last_seen_tick = in.u32(); c.fresh_ticks_left = in.u32();
        if (c.fresh_ticks_left > Intelligence::kFreshTicks) return false;
        if (!c.restore_confidence(in.u8())) return false;
        c.currently_observed = in.boolean();
        return in.ok();
    }
};

template<> struct Codec<Harvester> {
    static void write(ByteWriter& out, const Harvester& c) { out.u32(c.node_id); out.u32(c.last_extraction_tick); out.i64(c.current_amount.raw()); }
    static bool read(ByteReader& in, Harvester& c) { c.node_id = in.u32(); c.last_extraction_tick = in.u32(); c.current_amount = Amount::from_raw(in.i64()); return in.ok(); }
};

template<> struct Codec<OffRoadWear> {
    static void write(ByteWriter& out, const OffRoadWear& c) {
        out.i64(c.accumulated.raw()); out.i64(c.distance_traveled.raw()); out.u8(static_cast<uint8_t>(c.unit_type));
    }
    static bool read(ByteReader& in, OffRoadWear& c) {
        c.accumulated = Amount::from_raw(in.i64()); c.distance_traveled = Fixed::from_raw(in.i64());
        c.unit_type = static_cast<UnitType>(in.u8());   // unit types are data-driven; any byte names a slot
        return in.ok();
    }
};

template<> struct Codec<PortFacility> {
    static void write(ByteWriter& out, const PortFacility& c) { out.u32(c.port_id); }
    static bool read(ByteReader& in, PortFacility& c) { c.port_id = in.u32(); return in.ok(); }
};

// The order components are written in is the list's (ecs/component_types.hpp, SavedComponents).
// The position in it is the bit in the mask on the wire.
using Components = SavedComponents;

template<typename... Ts>
void write_entity(ByteWriter& out, const ComponentManager& components, EntityId id, ComponentList<Ts...>) {
    uint32_t bits = 0;
    uint32_t index = 0;
    ((bits |= (components.get_component<Ts>(id) ? 1u : 0u) << index++), ...);
    out.u32(id);
    out.u32(bits);
    index = 0;
    ((((bits >> index++) & 1u) ? Codec<Ts>::write(out, *components.get_component<Ts>(id)) : void()), ...);
}

template<typename... Ts>
bool read_entity(ByteReader& in, ComponentManager& components, EntityId id, uint32_t bits, ComponentList<Ts...>) {
    bool ok = true;
    uint32_t index = 0;
    ((ok = ok && (((bits >> index++) & 1u) == 0 || [&] {
        Ts value{};
        if (!Codec<Ts>::read(in, value)) return false;
        components.add_component(id, value);
        return true;
    }())), ...);
    return ok;
}

template<typename... Ts>
constexpr uint32_t known_bits(ComponentList<Ts...>) { return (sizeof...(Ts) >= 32) ? 0xFFFFFFFFu : ((1u << sizeof...(Ts)) - 1u); }

template<typename... Ts>
ComponentMask known_mask(ComponentList<Ts...>) { return (component_mask<Ts>() | ...); }

}  // namespace

void write_components(ByteWriter& out, const ComponentManager& components) {
    // Those with a component of this section: an entity with only orders (one that has ended and
    // whose flight or builds are not yet taken off) is in the order section alone.
    const ComponentMask here = known_mask(Components{});
    std::vector<EntityId> entities = components.all_entities();
    std::erase_if(entities, [&](EntityId id) { return (components.get_mask(id) & here) == 0; });
    out.u32(static_cast<uint32_t>(entities.size()));
    for (const EntityId id : entities) write_entity(out, components, id, Components{});
}

bool read_components(ByteReader& in, ComponentManager& components) {
    components.cleanup_all();
    const uint32_t count = in.u32();
    // Each entity is at least an id and a mask.
    if (!state_io::plausible(in, count, 8)) return false;
    bool first = true;
    EntityId previous = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const EntityId id = in.u32();
        const uint32_t bits = in.u32();
        if (!in.ok() || id >= kMostEntityIds || (!first && id <= previous) || bits == 0 || (bits & ~known_bits(Components{})) != 0 ||
            !read_entity(in, components, id, bits, Components{})) {
            components.cleanup_all();
            return false;
        }
        first = false;
        previous = id;
    }
    return true;
}

ComponentMask unserialized_component_mask(const ComponentManager& components) {
    // This section, the order section (order_state.cpp) and the modules' tables (TableComponents).
    static_assert(SavedComponents::size + OrderComponents::size + TableComponents::size == GameComponents::size,
                  "every component is written by one of the sections");
    const ComponentMask known = known_mask(Components{}) | known_mask(OrderComponents{}) | known_mask(TableComponents{});
    ComponentMask unknown = 0;
    for (const EntityId id : components.all_entities()) unknown |= components.get_mask(id) & ~known;
    return unknown;
}

}  // namespace rts
