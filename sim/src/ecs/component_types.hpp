#pragma once
// Every component type there is, in one fixed list.
//
// A type's number is its place in the list: the bit it has in an entity's mask. The numbers are
// the same on every machine and in every build, and never depend on which code ran first. A type
// that is not in the list does not compile as a component. The first part of the list is also the
// order the component section of a save is written in (simulation/component_state.cpp), so it only
// grows at the end, and that is a save format change.

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace rts {

struct Position;
struct Velocity;
struct Health;
struct Material;
struct Faction;
struct Weapon;
struct UnitData;
struct GroundSteering;
struct Aircraft;
struct Airbase;
struct Carrier;
struct NavalVessel;
struct RecoveryFacility;
struct Recovered;
struct Intelligence;
struct Harvester;
struct OffRoadWear;
struct PortFacility;
struct MoveTarget;
struct MoveQueue;
struct PatrolOrder;
struct ReconFlight;
struct FerryFlight;
struct AirOrbit;
struct EngineerBuilds;
struct PendingFire;
struct AttackOrder;
struct FlightDeckOperations;
struct SafeReturnCacheEntry;
struct UnitCapabilities;
struct UnitGroup;

using ComponentType = uint16_t;
using ComponentMask = uint64_t;

constexpr std::size_t MAX_COMPONENTS = 64;   // the bits of a mask

template<typename... Ts>
struct ComponentList {
    static constexpr std::size_t size = sizeof...(Ts);
    static_assert(size <= MAX_COMPONENTS, "a mask has one bit for each component type");

    template<typename T>
    static constexpr bool contains = (std::is_same_v<T, Ts> || ...);

    // Its place in the list. Only for a type the list holds.
    template<typename T>
        requires contains<T>
    static constexpr ComponentType index() {
        constexpr bool matches[] = {std::is_same_v<T, Ts>...};
        ComponentType place = 0;
        while (!matches[place]) ++place;
        return place;
    }
};

template<typename A, typename B> struct JoinedComponents;
template<typename... As, typename... Bs>
struct JoinedComponents<ComponentList<As...>, ComponentList<Bs...>> {
    using type = ComponentList<As..., Bs...>;
};

// The components of the component section of a save, in the order it writes them.
using SavedComponents = ComponentList<Position, Velocity, Health, Material, Faction, Weapon, UnitData,
                                      GroundSteering, Aircraft, Airbase, Carrier, NavalVessel,
                                      RecoveryFacility, Recovered, Intelligence, Harvester, OffRoadWear,
                                      PortFacility>;

// Standing movement orders and flight plans. A save writes these as tables of their own, before the
// world (simulation/order_state.cpp), not in the component section.
using OrderComponents = ComponentList<MoveTarget, MoveQueue, PatrolOrder, ReconFlight, FerryFlight,
                                      AirOrbit, EngineerBuilds>;

// What a module keeps for each unit or facility. A save writes each as a table in that module's own
// section (combat/combat_state.cpp, simulation/manager_state.cpp), where it was when it was a table
// of the module's. A unit's group is a table of its own, after the territory's
// (simulation/manager_state.cpp).
using TableComponents = ComponentList<PendingFire, AttackOrder, FlightDeckOperations, SafeReturnCacheEntry,
                                      UnitCapabilities, UnitGroup>;

using GameComponents =
    JoinedComponents<JoinedComponents<SavedComponents, OrderComponents>::type, TableComponents>::type;

// A component that ending its entity does not take away: the system that acts on it takes it off
// itself on its next run, when it finds the entity gone. Until then it is still saved and hashed.
// (This is how long these two orders have always lasted.) A module's table components last as the
// tables did: until their module takes them off, which for a facility's flight deck and a unit's
// capabilities is not until the match ends.
template<typename T> inline constexpr bool outlives_entity = false;
template<> inline constexpr bool outlives_entity<ReconFlight> = true;
template<> inline constexpr bool outlives_entity<EngineerBuilds> = true;
template<> inline constexpr bool outlives_entity<PendingFire> = true;
template<> inline constexpr bool outlives_entity<AttackOrder> = true;
template<> inline constexpr bool outlives_entity<FlightDeckOperations> = true;
template<> inline constexpr bool outlives_entity<SafeReturnCacheEntry> = true;
template<> inline constexpr bool outlives_entity<UnitCapabilities> = true;

}  // namespace rts
