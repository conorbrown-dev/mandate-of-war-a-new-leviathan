// The compiler refuses a host that writes to a match directly. Each question below is asked twice:
// of Simulation, which must answer no, and of the tests' seam, which must answer yes. The second
// keeps the first honest: a question with a wrong argument would answer no to both. If a direct
// write becomes public again, this file stops compiling.

#include <cstdint>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "support/simulation_test_access.hpp"
#include "test_framework.hpp"

namespace {

using namespace rts;

void check(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

// One question: can `object.call` be written?
#define MOW_CAN(name, ...)                                                                          \
    template <class T>                                                                              \
    concept can_##name = requires(T object) { object.name(__VA_ARGS__); };                          \
    static_assert(!can_##name<Simulation&>, "a host can call Simulation::" #name);                   \
    static_assert(can_##name<SimulationTestAccess>, "the question about " #name " asks nothing")

const Fixed at{};
const Amount amount{};
const EntityId id{};
const FactionId side{};
const UnitType type{};
const std::vector<EntityId> ids;
const std::vector<ControlPointDefinition> points;
const InstallationType installation{};
const GroundTransport mode{};

MOW_CAN(create_unit, at, at);
MOW_CAN(move_unit, id, at, at);
MOW_CAN(move_unit_with_route, id, at, at, at, at);
MOW_CAN(queue_unit_move_with_route, id, at, at, at, at);
MOW_CAN(move_units_formation, ids, at, at, at, false);
MOW_CAN(stop_unit, id);
MOW_CAN(attack_unit, id, id);
MOW_CAN(destroy_unit, id);
MOW_CAN(patrol_unit, id, at, at);
MOW_CAN(return_unit, id);
MOW_CAN(build_structure, id, at, at, type);
MOW_CAN(install_fob, id, at, at, installation);
MOW_CAN(requisition_unit, id, at, at, type);
MOW_CAN(harvest_resource, id, at, at);
MOW_CAN(destroy_resource_site, id, at, at);
MOW_CAN(defend_area, id, at, at);
MOW_CAN(apply_damage, id, amount);
MOW_CAN(combat_event_world);
MOW_CAN(configure_world_size, at, at);
MOW_CAN(configure_theater_landmasses, at, at, at, at, at, at, at, at);
MOW_CAN(block_civilian_area, at, at, at);
MOW_CAN(queue_structure, id, side, std::uint8_t{0}, at, at);
MOW_CAN(queue_road, id, side, at, at, at, at);
MOW_CAN(add_public_road, at, at, at, at);
MOW_CAN(create_faction_base, side, at, at);
MOW_CAN(initialize_faction, side, at, at);
MOW_CAN(create_unit_with_type, at, at, type, side);
MOW_CAN(set_unit_cap_per_player, 1);
MOW_CAN(set_unit_faction, id, side);
MOW_CAN(enable_ai, false);
MOW_CAN(track_player_intelligence, side, true);
MOW_CAN(track_players_intelligence, std::uint8_t{1});
MOW_CAN(record_world_summary, std::declval<const WorldSummary&>());
MOW_CAN(play_back_commands, std::vector<InputCommand>());
MOW_CAN(begin_control_point_battle, points, side, side, std::uint32_t{1});
MOW_CAN(configure_reinforcement_delivery, at, at, at, side);
MOW_CAN(select_reinforcement_delivery_zone, side, at, at);
MOW_CAN(request_reinforcement_delivery, side);
MOW_CAN(set_reinforcement_resources, side, amount, amount);
MOW_CAN(set_delivery_rule, std::declval<const DeliveryRule&>());
MOW_CAN(set_forces_by_transport, true);
MOW_CAN(set_ground_fuel_burn, true);
MOW_CAN(set_landing_zone, side, at, at);
MOW_CAN(order_unit, side, type, at, at);
MOW_CAN(order_delivery, side, type);
MOW_CAN(configure_transport_route, side, mode, at, at, at, at);
MOW_CAN(order_delivery_via, side, type, mode);
MOW_CAN(order_paradrop, side, type, at, at, 1);
MOW_CAN(order_sea_delivery, side, type, std::uint32_t{0});
MOW_CAN(order_naval_unit, side, type);
MOW_CAN(add_port, std::uint32_t{1}, at, at, at, at, at, at, 0);
MOW_CAN(begin_match, id, id);
MOW_CAN(configure_key_site_victory, ids, 1, std::uint32_t{1});
MOW_CAN(request_fuel_shipment, side);
MOW_CAN(request_sea_fuel_shipment, side);
MOW_CAN(assign_fuel_depot, id, side);
MOW_CAN(assign_material_site, id, side);
MOW_CAN(navigation_for, id);

#undef MOW_CAN

// The managers and resources: a host's view of each is const, and so are the grids.
#define MOW_READ_ONLY(name)                                                                       \
    static_assert(std::is_const_v<std::remove_reference_t<decltype(std::declval<Simulation&>().name())>>, \
                  "a host can write through Simulation::" #name);                                  \
    static_assert(!std::is_const_v<std::remove_reference_t<decltype(std::declval<SimulationTestAccess>().name())>>)

MOW_READ_ONLY(pathfinding);
MOW_READ_ONLY(naval_pathfinding);
MOW_READ_ONLY(logistics_manager);
MOW_READ_ONLY(combat_manager);
MOW_READ_ONLY(spatial_grid);
MOW_READ_ONLY(production_manager);
MOW_READ_ONLY(requisition_manager);
MOW_READ_ONLY(command_manager);
MOW_READ_ONLY(component_manager);
MOW_READ_ONLY(ai_manager);
MOW_READ_ONLY(terrain);
MOW_READ_ONLY(territorial_control);
MOW_READ_ONLY(territorial_control_manager);
MOW_READ_ONLY(port_network);
MOW_READ_ONLY(power_grid);
MOW_READ_ONLY(match_record);

#undef MOW_READ_ONLY

// A component read through a host's view cannot be written either.
static_assert(std::is_const_v<std::remove_pointer_t<
                  decltype(std::declval<Simulation&>().component_manager().get_component<Health>(EntityId{}))>>);

}  // namespace

TEST(a_unit_staged_through_the_tests_seam_is_the_one_a_host_reads) {
    Simulation simulation;
    simulation.start();
    const EntityId unit = test_access(simulation).create_unit(Fixed::from_int(5), Fixed::from_int(6)).id;
    const auto* health = simulation.component_manager().get_component<Health>(unit);
    check(health != nullptr, "the host's read-only view sees the unit");
    check(&simulation.component_manager() == &test_access(simulation).component_manager(), "one component store");
}
