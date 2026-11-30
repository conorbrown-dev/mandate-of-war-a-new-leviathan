#include <stdexcept>
#include <vector>

#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

// Orders that used to reach the simulation as direct calls (S12): each is a
// command now. Issuing one changes nothing; the next tick applies it.

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

void theatre(Simulation& s) {
    test_access(s).terrain().load_from_file("godot/project/scenarios/terrain.json");
    test_access(s).configure_world_size(fx(40000.0f), fx(40000.0f));
    test_access(s).configure_theater_landmasses(fx(-12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f), fx(12500.0f), fx(0.0f), fx(14000.0f), fx(38000.0f));
    s.start();
    test_access(s).enable_ai(false);
}

constexpr FactionId kSide = FactionId::INDUSTRIAL_EXPERIMENTAL;
}  // namespace

TEST(a_road_order_is_a_command_that_runs_on_the_next_tick) {
    Simulation s;
    theatre(s);
    const auto base = test_access(s).create_faction_base(kSide, fx(-17500.0f), fx(-1500.0f));
    const auto engineer = static_cast<EntityId>(test_access(s).create_unit_with_type(fx(-17500.0f), fx(-1500.0f), UnitType::INDUSTRIAL_ENGINEERING, kSide));
    check(base != INVALID_ENTITY && engineer != INVALID_ENTITY, "base and engineer exist");
    const auto line = test_access(s).production_manager().faction_line(kSide);
    const Amount before = test_access(s).production_manager().storages().at(line).metal_storage;

    check(s.road_order_refusal(engineer, kSide, fx(-17500.0f), fx(-1500.0f), fx(-15000.0f), fx(-1500.0f)).empty(), "a clear route is accepted");
    check(s.issue_queue_road_command(engineer, kSide, fx(-17500.0f), fx(-1500.0f), fx(-15000.0f), fx(-1500.0f)) == 1, "the order is queued");
    check(s.road_network().segments().empty() && test_access(s).production_manager().storages().at(line).metal_storage == before,
          "issuing the order changes nothing yet");
    check(s.command_log().empty(), "(it is waiting in the queue, not in the log)");
    s.step();
    check(s.road_network().segments().size() == 1, "the next tick queues the road");
    check(test_access(s).production_manager().storages().at(line).metal_storage == before - get_road_settings().material_cost, "and pays for it once");
    check(s.command_log().size() == 1 && s.command_log()[0].cmd_type == static_cast<uint8_t>(CommandType::QUEUE_ROAD),
          "the order is in the command log, so a replay contains it");
}

TEST(a_road_order_is_refused_for_water_a_stranger_or_an_empty_purse) {
    Simulation s;
    theatre(s);
    test_access(s).create_faction_base(kSide, fx(-17500.0f), fx(-1500.0f));
    test_access(s).create_faction_base(FactionId::ELITE_PRECISION, fx(17500.0f), fx(-1500.0f));
    const auto engineer = static_cast<EntityId>(test_access(s).create_unit_with_type(fx(-17500.0f), fx(-1500.0f), UnitType::INDUSTRIAL_ENGINEERING, kSide));
    check(!s.road_order_refusal(engineer, kSide, fx(-500.0f), fx(0.0f), fx(500.0f), fx(0.0f)).empty(), "a route through the water channel is refused");
    check(s.issue_queue_road_command(engineer, kSide, fx(-500.0f), fx(0.0f), fx(500.0f), fx(0.0f)) == 0, "and not queued");
    check(!s.road_order_refusal(engineer, FactionId::ELITE_PRECISION, fx(-17500.0f), fx(-1500.0f), fx(-15000.0f), fx(-1500.0f)).empty(),
          "another side cannot use this engineer");
    check(!s.road_order_refusal(999999, kSide, fx(-17500.0f), fx(-1500.0f), fx(-15000.0f), fx(-1500.0f)).empty(), "a missing unit is refused");
    const auto storage = test_access(s).production_manager().faction_storage(kSide);
    test_access(s).production_manager().update_storage(storage, -test_access(s).production_manager().storages().at(storage).metal_storage, Amount::zero());
    check(!s.road_order_refusal(engineer, kSide, fx(-17500.0f), fx(-1500.0f), fx(-15000.0f), fx(-1500.0f)).empty(), "no Materials, no road");
}

TEST(a_unit_order_and_a_structure_order_run_from_the_command_post) {
    Simulation s;
    theatre(s);
    test_access(s).create_faction_base(kSide, fx(-17500.0f), fx(-1500.0f));
    const auto line = test_access(s).production_manager().faction_line(kSide);
    const auto queued = [&] { return test_access(s).production_manager().production_lines().at(line).queue.size(); };

    check(s.unit_order_refusal(kSide, UnitType::INDUSTRIAL_ENGINEERING).empty(), "the side may order its own unit");
    check(s.issue_queue_unit_command(kSide, UnitType::INDUSTRIAL_ENGINEERING, fx(0.0f), fx(0.0f)) == 1, "the unit order is queued");
    check(queued() == 0, "nothing is built by the order alone");
    s.step();
    check(queued() == 1, "the next tick puts the unit in the production queue");
    check(!s.unit_order_refusal(kSide, UnitType::ELITE_MAIN_BATTLE_TANK).empty(), "a unit of another side is refused");
    check(s.issue_queue_unit_command(kSide, UnitType::ELITE_MAIN_BATTLE_TANK, fx(0.0f), fx(0.0f)) == 0, "and not queued");

    const std::string refusal = s.structure_order_refusal(kSide, 0, fx(-16500.0f), fx(-1500.0f));
    check(refusal.empty(), refusal.c_str());
    const size_t before = queued();
    check(s.issue_faction_structure_command(kSide, 0, fx(-16500.0f), fx(-1500.0f)) == 1, "the structure order is queued");
    s.step();
    check(queued() == before + 1, "the next tick queues the structure");
    check(!s.structure_order_refusal(kSide, 9, fx(0.0f), fx(0.0f)).empty(), "an unknown structure is refused");
    check(!s.structure_order_refusal(kSide, 0, fx(0.0f), fx(0.0f)).empty(), "a structure in the water is refused");
}

TEST(a_site_order_destroys_only_a_site_in_reach) {
    Simulation s;
    s.start();
    test_access(s).enable_ai(false);
    test_access(s).create_faction_base(FactionId::ELITE_PRECISION, fx(-100.0f), fx(0.0f));
    const auto unit = static_cast<EntityId>(test_access(s).create_unit_with_type(fx(0.0f), fx(0.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
    test_access(s).production_manager().add_resource_node(900001, ResourceNode{fx(100.0f), fx(100.0f), Amount::from_int(500), Amount::from_int(500), ResourceNode::Type::METAL, false});
    check(!s.destroy_site_refusal(unit, fx(500.0f), fx(500.0f)).empty(), "no site there");
    check(s.issue_destroy_site_command(unit, FactionId::ELITE_PRECISION, fx(500.0f), fx(500.0f)) == 0, "nothing to order");
    check(s.destroy_site_refusal(unit, fx(100.0f), fx(100.0f)).empty(), "a site is accepted");
    check(s.issue_destroy_site_command(unit, FactionId::ELITE_PRECISION, fx(100.0f), fx(100.0f)) == 1, "the order is queued");
    check(test_access(s).production_manager().resource_nodes().size() == 1, "the site stands until the tick");
    s.step();
    check(test_access(s).production_manager().resource_nodes().empty(), "the next tick destroys it");
}

TEST(a_delivery_is_selected_and_requested_by_commands_and_pays_once) {
    Simulation s;
    test_access(s).configure_world_size(fx(40000.0f), fx(40000.0f));  // command positions are int16 at a scale chosen from the world size
    s.start();
    test_access(s).enable_ai(false);
    test_access(s).create_faction_base(FactionId::ELITE_PRECISION, fx(-100.0f), fx(0.0f));
    test_access(s).territorial_control_manager().add_installation(fx(2000.0f), fx(0.0f), InstallationType::AIRFIELD, FactionId::ELITE_PRECISION);
    test_access(s).territorial_control_manager().add_installation(fx(-2000.0f), fx(0.0f), InstallationType::AIRFIELD, FactionId::ELITE_PRECISION);
    check(test_access(s).configure_reinforcement_delivery(fx(0.0f), fx(0.0f), fx(20.0f), FactionId::ELITE_PRECISION), "delivery configured");
    check(s.reinforcement_delivery().state() == ReinforcementDeliveryState::READY, "two airfields need a choice");
    const auto line = test_access(s).production_manager().faction_line(FactionId::ELITE_PRECISION);
    const Amount before = test_access(s).production_manager().storages().at(line).metal_storage;

    check(!s.reinforcement_request_refusal(FactionId::ELITE_PRECISION).empty(), "no airfield chosen, no request");
    check(s.issue_reinforcement_request_command(FactionId::ELITE_PRECISION) == 0, "so it is not queued");
    check(!s.reinforcement_zone_refusal(FactionId::ELITE_PRECISION, fx(9000.0f), fx(9000.0f)).empty(), "a click far from any airfield is refused");
    check(s.issue_reinforcement_zone_command(FactionId::ELITE_PRECISION, fx(2000.0f), fx(0.0f)) == 1, "clicking an airfield queues the choice");
    check(s.reinforcement_delivery().state() == ReinforcementDeliveryState::READY, "which has not happened yet");
    s.step();
    check(s.reinforcement_delivery().state() == ReinforcementDeliveryState::SELECTED, "the next tick selects it");

    check(s.reinforcement_request_refusal(FactionId::ELITE_PRECISION).empty(), "now a request is accepted");
    check(s.issue_reinforcement_request_command(FactionId::ELITE_PRECISION) == 1, "and queued");
    s.step();
    check(s.reinforcement_delivery().state() == ReinforcementDeliveryState::INCOMING, "the transport is on its way");
    check(test_access(s).production_manager().storages().at(line).metal_storage == before - Amount::from_int(260), "paid exactly once");
    check(!s.reinforcement_request_refusal(FactionId::ELITE_PRECISION).empty(), "a second request is refused while it is inbound");
    check(s.issue_reinforcement_request_command(FactionId::ELITE_PRECISION) == 0, "and not queued");
}

TEST(the_fuel_shipment_refusal_agrees_with_what_the_request_does) {
    Simulation s;
    s.start();
    test_access(s).enable_ai(false);
    test_access(s).create_faction_base(FactionId::ELITE_PRECISION, fx(-100.0f), fx(0.0f));
    check(!s.fuel_shipment_refusal(FactionId::ELITE_PRECISION, false).empty(), "no airfield: refused");
    check(!test_access(s).request_fuel_shipment(FactionId::ELITE_PRECISION), "and the request agrees");
    check(!s.fuel_shipment_refusal(FactionId::ELITE_PRECISION, true).empty(), "no port: refused by sea");
    check(!test_access(s).request_sea_fuel_shipment(FactionId::ELITE_PRECISION), "and the sea request agrees");
}

TEST(orders_given_by_commands_replay_to_the_same_state) {
    const auto play = [](std::vector<uint64_t>& hashes) {
        Simulation s;
        theatre(s);
        test_access(s).create_faction_base(kSide, fx(-17500.0f), fx(-1500.0f));
        const auto engineer = static_cast<EntityId>(test_access(s).create_unit_with_type(fx(-17500.0f), fx(-1500.0f), UnitType::INDUSTRIAL_ENGINEERING, kSide));
        for (int tick = 0; tick < 60; ++tick) {
            if (tick == 3) s.issue_queue_road_command(engineer, kSide, fx(-17500.0f), fx(-1500.0f), fx(-15000.0f), fx(-1500.0f));
            if (tick == 5) s.issue_queue_unit_command(kSide, UnitType::INDUSTRIAL_ENGINEERING, fx(0.0f), fx(0.0f));
            s.step();
            hashes.push_back(s.full_state_hash());
        }
    };
    std::vector<uint64_t> first, second;
    play(first);
    play(second);
    check(first == second, "the same orders at the same ticks give the same state on every tick");
    check(first[2] != first[4], "and the orders really changed the state");
}

TEST(a_unit_ordered_by_transport_is_paid_for_and_inbound_after_the_next_tick) {
    Simulation s;
    theatre(s);
    test_access(s).create_faction_base(kSide, fx(-17500.0f), fx(-1500.0f));
    test_access(s).set_forces_by_transport(true);
    check(test_access(s).set_landing_zone(kSide, Fixed::from_int(-16500), Fixed::from_int(-1500)), "a landing zone is set");
    const UnitType type = UnitType::INDUSTRIAL_MBT;
    check(s.needs_delivery(type), "a ground unit is delivered when the transport rule is on");
    const std::string refusal = s.unit_order_refusal(kSide, type);
    check(refusal.empty(), refusal.c_str());
    const auto line = test_access(s).production_manager().faction_line(kSide);
    const Amount before = test_access(s).production_manager().storages().at(line).metal_storage;
    check(s.issue_queue_unit_command(kSide, type, fx(0.0f), fx(0.0f)) == 1, "the order is queued");
    check(s.inbound_count(kSide) == 0 && test_access(s).production_manager().storages().at(line).metal_storage == before, "and has done nothing yet");
    s.step();
    check(s.inbound_count(kSide) == 1, "the next tick sends the unit");
    check(test_access(s).production_manager().storages().at(line).metal_storage < before, "and pays for it");
}

TEST(the_simulation_keeps_the_players_last_known_record_of_enemies_itself) {
    const auto setup = [](Simulation& s, bool tracking) {
        test_access(s).configure_world_size(fx(40000.0f), fx(40000.0f));
        s.start();
        test_access(s).enable_ai(false);
        test_access(s).track_player_intelligence(FactionId::ELITE_PRECISION, tracking);
    };
    const auto make = [](Simulation& s, FactionId side, float x) {
        return static_cast<EntityId>(test_access(s).create_unit_with_type(fx(x), fx(0.0f), side == FactionId::ELITE_PRECISION ? UnitType::ELITE_MAIN_BATTLE_TANK : UnitType::MASS_SWARM_TANK, side));
    };
    const auto record_for = [](Simulation& s, EntityId id) -> const Intelligence* {
        static std::vector<Intelligence> keep;
        keep = test_access(s).logistics_manager().intelligence_snapshot();
        for (const auto& intel : keep) if (intel.entity_id == id) return &intel;
        return nullptr;
    };

    Simulation off;
    setup(off, false);
    make(off, FactionId::ELITE_PRECISION, 0.0f);
    const EntityId seen_off = make(off, FactionId::MASS_WARFARE, 40.0f);
    for (int i = 0; i < 3; ++i) off.step();
    check(record_for(off, seen_off) == nullptr && !off.tracking_player_intelligence(), "with tracking off nothing is recorded");

    Simulation s;
    setup(s, true);
    const EntityId own = make(s, FactionId::ELITE_PRECISION, 0.0f);
    const EntityId near_enemy = make(s, FactionId::MASS_WARFARE, 40.0f);
    const EntityId far_enemy = make(s, FactionId::MASS_WARFARE, 9000.0f);
    s.step();
    s.step();
    const Intelligence* near_record = record_for(s, near_enemy);
    check(near_record != nullptr && near_record->currently_observed && near_record->last_seen_tick == s.simulation_tick(),
          "an enemy in sight is recorded and refreshed every tick");
    check(record_for(s, far_enemy) == nullptr, "an enemy never in sight leaves no record");
    check(record_for(s, own) == nullptr, "the observer's own units are not contacts");

    // The contact walks out of sight: its record stops refreshing and stays at the last place it was seen.
    check(s.issue_move_commands({near_enemy}, FactionId::MASS_WARFARE, fx(8000.0f), fx(0.0f), fx(3.0f), false) == 1, "the enemy is ordered away");
    Fixed last_seen_x;
    bool lost = false;
    for (int i = 0; i < 1500 && !lost; ++i) {
        s.step();
        if (const Intelligence* record = record_for(s, near_enemy); record && !record->currently_observed) {
            lost = true;
            last_seen_x = record->last_x;
        }
    }
    check(lost, "the record becomes a stale last-known contact once the unit leaves sight");
    for (int i = 0; i < 40; ++i) s.step();
    const Intelligence* stale = record_for(s, near_enemy);
    check(stale && !stale->currently_observed && stale->last_x == last_seen_x, "a stale record keeps the last-known position, not the live one");
    check(fx(fl(s.get_unit_x(near_enemy))) != last_seen_x, "(the live unit is no longer where it was last seen)");
    check(s.simulation_tick() - stale->last_seen_tick >= 40, "and its age keeps growing");
}
