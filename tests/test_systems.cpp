// Systems that had no test of their own: each is given a tiny world, run a few ticks, and held to
// what it does to the data. A system that can be handed its own world is; one that needs the
// removal of units, or the tick itself, runs in a match with next to nothing in it.
#include <deque>
#include <stdexcept>
#include <string>
#include <vector>

#include "combat/combat_manager.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/harvester.hpp"
#include "ecs/components/intelligence.hpp"
#include "ecs/components/naval_vessel.hpp"
#include "ecs/components/orders.hpp"
#include "ecs/components/recovery_facility.hpp"
#include "economy/harvest_system.hpp"
#include "environment/road_system.hpp"
#include "logistics/grounded_aircraft_system.hpp"
#include "logistics/logistics_system.hpp"
#include "logistics/return_leg_system.hpp"
#include "movement/contact_grid_system.hpp"
#include "production/requisition_manager.hpp"
#include "simulation/movement_tuning.hpp"
#include "simulation/network_port.hpp"
#include "simulation/simulation.hpp"
#include "spatial/spatial_grid.hpp"
#include "test_framework.hpp"
#include "fx.hpp"

using namespace rts;

namespace {

void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

EntityId unit_at(Simulation& s, float x, float y, UnitType type = UnitType::ELITE_MAIN_BATTLE_TANK,
                 FactionId side = FactionId::ELITE_PRECISION) {
    const int id = s.create_unit_with_type(fx(x), fx(y), type, side);
    check(id > 0, "the unit is made");
    return static_cast<EntityId>(id);
}

Simulation& quiet(Simulation& s) {
    s.start();
    s.enable_ai(false);
    return s;
}

Aircraft flying(float x, float y) {
    Aircraft plane{};
    plane.x = fx(x);
    plane.y = fx(y);
    plane.fuel = plane.max_fuel = Amount::from_int(1000);
    plane.material = plane.max_material = Amount::from_int(100);
    plane.cruise_speed = Fixed::from_int(100);
    plane.status = Aircraft::Status::AIRBORNE;
    plane.type = Aircraft::Type::CONVENTIONAL;
    plane.mission = Aircraft::Mission::PATROL;
    plane.target_base = INVALID_ENTITY;
    plane.closest_recovery_facility = INVALID_ENTITY;
    plane.queue_slot = -1;
    return plane;
}

}  // namespace

TEST(system_contact_grid_marks_the_living_by_side_on_its_refresh_ticks) {
    EntityManager entities{false};
    ComponentManager components;
    const auto add = [&](float x, FactionId side, bool dead) {
        const EntityId id = entities.create_entity().id;
        components.add_component(id, Position{fx(x), fx(0.0f), fx(0.0f)});
        components.add_component(id, Faction{side});
        components.add_component(id, Health{Amount::from_int(1), Amount::from_int(1), dead});
        return id;
    };
    const EntityId enemy = add(0.0f, FactionId::MASS_WARFARE, false);
    add(5000.0f, FactionId::INDUSTRIAL_EXPERIMENTAL, true);
    ContactGrid grid;
    const uint32_t refresh = movement::tuning().contact_refresh_ticks;
    check(refresh > 1, "the data refreshes it every few ticks");
    movement::contact_grid_system(grid, components, entities, 1);
    check(movement::near_enemy(grid, fx(10.0f), fx(0.0f), FactionId::ELITE_PRECISION), "an enemy is near");
    check(!movement::near_enemy(grid, fx(10.0f), fx(0.0f), FactionId::MASS_WARFARE), "one's own side is no enemy");
    check(!movement::near_enemy(grid, fx(5000.0f), fx(0.0f), FactionId::ELITE_PRECISION), "the dead are not marked");
    components.get_component<Position>(enemy)->x = fx(9000.0f);
    movement::contact_grid_system(grid, components, entities, 2);
    check(movement::near_enemy(grid, fx(10.0f), fx(0.0f), FactionId::ELITE_PRECISION), "between refreshes it is as it was");
    movement::contact_grid_system(grid, components, entities, 1 + refresh);
    check(!movement::near_enemy(grid, fx(10.0f), fx(0.0f), FactionId::ELITE_PRECISION), "the next refresh sees the move");
}

TEST(system_casualties_ends_units_with_no_health_left_and_their_orders) {
    Simulation s;
    quiet(s);
    const EntityId lost = unit_at(s, 0.0f, 0.0f);
    const EntityId kept = unit_at(s, 3000.0f, 0.0f);
    s.component_manager().add_component(lost, PatrolOrder{});
    s.component_manager().get_component<Health>(lost)->current = Amount::zero();   // not yet marked dead
    s.step();
    check(!s.component_manager().get_component<Position>(lost) && !s.component_manager().get_component<Health>(lost) &&
              !s.component_manager().get_component<PatrolOrder>(lost), "the unit and its order are gone");
    check(s.component_manager().get_component<Position>(kept) != nullptr && s.entity_count() == 1, "the other stays");
}

TEST(system_roads_makes_ground_cheaper_only_when_the_road_is_finished) {
    RoadNetwork roads;
    Pathfinding ground(400, 400, Fixed::one(), Fixed::from_int(-200), Fixed::from_int(-200));
    check(roads.queue(7, FactionId::ELITE_PRECISION, fx(-100.0f), fx(0.0f), fx(100.0f), fx(0.0f), fx(1.0f)), "the road is queued");
    const int cell_x = ground.to_grid_x(fx(0.0f)), cell_y = ground.to_grid_y(fx(0.0f));
    for (int tick = 0; tick < 19; ++tick) environment::road_system(roads, ground);
    check(!roads.segments().front().completed && ground.traversal_cost(cell_x, cell_y) == Fixed::one(), "nothing before it is done");
    environment::road_system(roads, ground);
    check(roads.segments().front().completed, "a second's work is twenty ticks");
    check(ground.traversal_cost(cell_x, cell_y) < Fixed::one(), "and the finished road is cheaper to drive");
}

TEST(system_grounded_aircraft_holds_a_unit_on_the_ground_where_its_aircraft_is) {
    EntityManager entities{false};
    ComponentManager components;
    SpatialGrid spatial;
    const auto add = [&](Aircraft::Status status) {
        const EntityId id = entities.create_entity().id;
        Aircraft plane = flying(500.0f, 40.0f);
        plane.status = status;
        components.add_component(id, plane);
        components.add_component(id, Position{fx(0.0f), fx(0.0f), fx(0.0f)});
        spatial.insert(id, fx(0.0f), fx(0.0f));
        return id;
    };
    const EntityId parked = add(Aircraft::Status::ON_GROUND);
    const EntityId airborne = add(Aircraft::Status::AIRBORNE);
    air::grounded_aircraft_system(components, entities, spatial);
    check(components.get_component<Position>(parked)->x == fx(500.0f) && components.get_component<Position>(parked)->y == fx(40.0f),
          "the parked unit is where its aircraft is");
    check(components.get_component<Position>(airborne)->x == fx(0.0f), "one in the air is left to movement");
    check(spatial.query_in_region(fx(500.0f), fx(40.0f), fx(1.0f)) == std::vector<EntityId>{parked}, "and the index moved with it");
}

TEST(system_aircraft_crashes_ends_every_crashed_plane) {
    Simulation s;
    quiet(s);
    const EntityId crashed = unit_at(s, 0.0f, 0.0f, UnitType::ELITE_T1_FIGHTER);
    const EntityId other = unit_at(s, 3000.0f, 0.0f, UnitType::ELITE_T1_FIGHTER);
    s.component_manager().get_component<Aircraft>(crashed)->status = Aircraft::Status::CRASHED;
    s.step();
    check(!s.component_manager().get_component<Aircraft>(crashed) && !s.component_manager().get_component<Position>(crashed),
          "the wreck is taken away");
    check(s.component_manager().get_component<Aircraft>(other) != nullptr, "the other plane stays");
}

TEST(system_safe_return_check_keeps_each_planes_way_home) {
    Simulation s;
    quiet(s);
    const EntityId strip = unit_at(s, 0.0f, 0.0f);
    Airbase airbase{};
    airbase.runway_capacity = 1;
    airbase.runway_usable = true;
    s.logistics_manager().add_airbase(strip, airbase);
    const EntityId plane = unit_at(s, 2000.0f, 0.0f, UnitType::ELITE_T1_FIGHTER);
    s.component_manager().add_component(plane, flying(2000.0f, 0.0f));
    check(!s.component_manager().get_component<SafeReturnCacheEntry>(plane), "no way home worked out yet");
    s.step();
    const auto* aircraft = s.component_manager().get_component<Aircraft>(plane);
    const auto* way = s.component_manager().get_component<SafeReturnCacheEntry>(plane);
    check(aircraft && way && way->estimate.facility_id == strip, "the way home is kept on the plane");
    check(aircraft->closest_recovery_facility == strip && aircraft->safe_return, "and the plane says it can get there");
}

TEST(system_return_legs_flies_a_returning_plane_a_tick_toward_home_and_asks_to_land) {
    EntityManager entities{false};
    ComponentManager components;
    LogisticsManager logistics;
    logistics.set_component_manager(&components);
    const EntityId strip = entities.create_entity().id;
    Airbase airbase{};
    airbase.runway_capacity = 1;
    airbase.runway_usable = true;
    logistics.add_airbase(strip, airbase);
    components.add_component(strip, Health{Amount::from_int(1), Amount::from_int(1)});   // without it, it counts as gone
    const EntityId id = entities.create_entity().id;
    Aircraft plane = flying(600.0f, 0.0f);
    plane.status = Aircraft::Status::RETURNING;
    plane.target_base = strip;
    components.add_component(id, plane);
    air::return_leg_system({components, entities, logistics});
    // 100 m/s is 5 m a tick (the leg is summed in single precision, so to within a millimetre).
    check(mow::sim::abs(components.get_component<Aircraft>(id)->x - fx(595.0f)) < Fixed::from_ratio(1, 1000),
          "one tick of cruise toward home");
    check(logistics.landing_queue_size(strip) == 0, "too far out to ask to land");
    for (int tick = 0; tick < 40 && logistics.landing_queue_size(strip) == 0; ++tick)
        air::return_leg_system({components, entities, logistics});
    check(logistics.landing_queue_size(strip) == 1 &&
              components.get_component<Aircraft>(id)->status == Aircraft::Status::QUEUED_FOR_LANDING,
          "inside the strip's reach it waits to land");
    check(components.get_component<FlightDeckOperations>(strip)->landing_queue == std::deque<EntityId>{id}, "on that strip's deck");
}

TEST(system_logistics_burns_endurance_and_fades_contacts) {
    ComponentManager components;
    LogisticsState state;
    Aircraft plane = flying(0.0f, 0.0f);
    plane.fuel = Amount::from_int(2);
    plane.fuel_consumption_rate = Amount::from_int(20);   // a second's use, so one a tick
    components.add_component(1, plane);
    components.add_component(2, NavalVessel{fx(0.0f), fx(0.0f), Amount::from_int(1), Amount::from_int(9), Amount::from_int(20), false});
    components.add_component(3, Intelligence{3, fx(0.0f), fx(0.0f), 1, 5, Intelligence::Confidence::HIGH, false});
    const air::LogisticsSystemWorld world{components, state};
    air::logistics_system(world);
    check(components.get_component<Aircraft>(1)->fuel == Amount::from_int(1) &&
              components.get_component<Aircraft>(1)->airborne_ticks == 1, "one tick of fuel and of time aloft");
    check(components.get_component<NavalVessel>(2)->is_stranded, "a dry ship is stranded");
    check(components.get_component<Intelligence>(3)->fresh_ticks_left == 4, "a contact out of sight fades");
    air::logistics_system(world);
    check(components.get_component<Aircraft>(1)->status == Aircraft::Status::CRASHED && state.crashed_aircraft_count == 1,
          "a plane out of fuel is lost, and counted");
}

TEST(system_requisition_takes_up_orders_and_cancels_those_with_nowhere_to_arrive) {
    RequisitionManager requisitions;
    ProductionManager production;
    TerritorialControlManager territory;
    const FactionId side = FactionId::ELITE_PRECISION;
    requisitions.add_requisition_order(side, UnitType::ELITE_MAIN_BATTLE_TANK, fx(0.0f), fx(0.0f), INVALID_ENTITY);
    requisitions.add_requisition_order(side, UnitType::ELITE_T1_FIGHTER, fx(0.0f), fx(0.0f), INVALID_ENTITY);
    requisitions.update(production, territory, 7);
    const auto& orders = requisitions.orders();
    check(orders[0].in_progress && orders[0].tick_ordered == 7 &&
              orders[0].tick_estimated_completion == 7 + production.get_build_ticks(UnitType::ELITE_MAIN_BATTLE_TANK),
          "an order is taken up at this tick, for its build time");
    check(orders[1].cancelled && !orders[1].in_progress, "a runway aircraft with no airfield is refused");
    territory.add_installation(fx(0.0f), fx(0.0f), InstallationType::AIRFIELD, side);
    requisitions.add_requisition_order(side, UnitType::ELITE_T1_FIGHTER, fx(0.0f), fx(0.0f), INVALID_ENTITY);
    requisitions.update(production, territory, 9);
    check(orders[2].in_progress && orders[0].tick_ordered == 7, "with one it is taken up, and the first keeps its tick");
}

TEST(system_harvest_works_the_extractor_of_every_living_harvester) {
    EntityManager entities{false};
    ComponentManager components;
    ProductionManager production;
    // The harvester's figure is used as the extractor's id; both are 5 here.
    production.add_resource_node(5, ResourceNode{fx(0.0f), fx(0.0f), Amount::from_int(100), Amount::from_int(100),
                                                 ResourceNode::Type::METAL, false});
    production.extractors()[5] = {fx(0.0f), fx(0.0f), 5, Amount::from_int(3), 0u, true, INVALID_ENTITY};
    const EntityId alive = entities.create_entity().id;
    components.add_component(alive, Harvester{5, 0, Amount::zero()});
    components.add_component(40, Harvester{5, 0, Amount::zero()});   // no such living entity
    economy::harvest_system(production, components, entities);
    economy::harvest_system(production, components, entities);
    check(production.resource_nodes().at(5).amount == Amount::from_int(94), "three a tick, once for the one living harvester");
}

TEST(system_player_intelligence_records_what_the_observer_sees_and_keeps_it_when_lost) {
    Simulation s;
    quiet(s);
    s.track_player_intelligence(FactionId::ELITE_PRECISION, true);
    const EntityId watcher = unit_at(s, 0.0f, 0.0f);
    const EntityId enemy = unit_at(s, 40.0f, 0.0f, UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
    s.component_manager().remove_component<Weapon>(watcher);
    s.component_manager().remove_component<Weapon>(enemy);
    s.step();
    const auto* seen = s.component_manager().get_component<Intelligence>(enemy);
    check(seen && seen->currently_observed && seen->last_seen_tick == 1 && seen->last_x == fx(40.0f), "the enemy in view is recorded");
    check(!s.component_manager().get_component<Intelligence>(watcher), "one's own units are not");
    s.destroy_unit(watcher);
    s.step();
    const Intelligence* kept = s.logistics_manager().get_intelligence(enemy);
    check(kept && !kept->currently_observed && kept->last_seen_tick == 1, "out of sight, the last record is kept");
}

TEST(system_network_commands_runs_what_the_port_hands_over) {
    struct Port final : NetworkPort {
        std::deque<InputCommand> waiting;
        int sent = 0;
        bool is_connected() const override { return false; }
        bool is_multiplayer_session() const override { return false; }
        void send_command(const InputCommand&) override { ++sent; }
        bool receive_command(InputCommand& command) override {
            if (waiting.empty()) return false;
            command = waiting.front();
            waiting.pop_front();
            return true;
        }
        void receive_packets() override {}
        void end_tick() override {}
        void reset() override {}
        void simulation_destroyed() override {}
    } port;
    Simulation s;
    quiet(s);
    const EntityId unit = unit_at(s, 0.0f, 0.0f);
    s.set_network_port(&port);
    InputCommand move{};
    move.tick_id = 1;
    move.entity_id = unit;
    move.player_id = static_cast<uint8_t>(FactionId::ELITE_PRECISION);
    move.cmd_type = static_cast<uint8_t>(CommandType::MOVE);
    move.target_x = 5000;   // hundredths of a metre in a theatre this small
    port.waiting.push_back(move);
    InputCommand foreign = move;
    foreign.player_id = static_cast<uint8_t>(FactionId::MASS_WARFARE);
    port.waiting.push_back(foreign);
    s.step();
    const auto* order = s.component_manager().get_component<MoveTarget>(unit);
    check(order && order->arrival.x == fx(50.0f), "the order that came over the port is carried out");
    check(s.command_log().size() == 1 && port.waiting.empty(), "and logged; one for another side's unit is refused");
    s.set_network_port(nullptr);
}

TEST(system_recon_flights_takes_up_its_station_loiters_and_leaves) {
    Simulation s;
    quiet(s);
    const EntityId plane = unit_at(s, 100.0f, 20.0f, UnitType::ELITE_T1_FIGHTER);
    s.component_manager().add_component(plane, ReconFlight{fx(100.0f), fx(20.0f), 3});
    s.step();
    const auto* flight = s.component_manager().get_component<ReconFlight>(plane);
    check(flight && flight->on_station && flight->loiter_ticks_left == 2 && flight->leg == 1 && !flight->leaving,
          "on station it flies its first leg and its time runs");
    s.step();
    s.step();
    flight = s.component_manager().get_component<ReconFlight>(plane);
    const auto* move = s.component_manager().get_component<MoveTarget>(plane);
    check(flight && flight->leaving && flight->loiter_ticks_left == 0, "when its time is up it leaves");
    check(move && move->arrival.x < fx(0.0f) && move->arrival.y == s.component_manager().get_component<Position>(plane)->y,
          "making for the west edge of the map");
}
