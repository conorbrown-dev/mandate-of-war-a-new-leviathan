#include <algorithm>
#include <functional>
#include <stdexcept>
#include <vector>

#include "ticks.hpp"
#include "ecs/component_manager.hpp"
#include "ecs/components/territorial_control.hpp"
#include "logistics/logistics.hpp"
#include "pathfinding/pathfinding.hpp"
#include "production/requisition_manager.hpp"
#include "simulation/control_point_battle.hpp"
#include "simulation/ports.hpp"
#include "simulation/power_grid.hpp"
#include "simulation/reinforcement_delivery.hpp"
#include "simulation/road_network.hpp"
#include "simulation/simulation.hpp"
#include "simulation/terrain.hpp"
#include "simulation/vision_map.hpp"
#include "spatial/spatial_grid.hpp"
#include "test_framework.hpp"
#include "fx.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

template<typename T>
std::vector<uint8_t> bytes_of(const T& thing) {
    mow::sim::ByteWriter out;
    thing.write(out);
    return out.data();
}

// Builds a fresh object, applies one change, and reports whether the bytes moved.
template<typename T>
bool change_is_visible(const std::function<void(T&)>& setup, const std::function<void(T&)>& change) {
    T before;
    setup(before);
    T after;
    setup(after);
    change(after);
    return bytes_of(before) != bytes_of(after);
}

PowerNode node(uint32_t id, PowerNodeKind kind, float x, float y, int owner) {
    PowerNode n;
    n.id = id; n.kind = kind; n.x = to_fixed(x); n.y = to_fixed(y); n.owner = owner;
    n.output_mw = Amount::from_int(kind == PowerNodeKind::STATION ? 50 : 0);
    n.demand_mw = Amount::from_int(kind == PowerNodeKind::LOAD ? 20 : 0);
    return n;
}

void grid_setup(PowerGrid& grid) {
    grid.add_node(node(1, PowerNodeKind::STATION, 0.0f, 0.0f, -1));
    grid.add_node(node(2, PowerNodeKind::LOAD, 500.0f, 0.0f, 0));
    grid.add_line(10, 1, 2, PowerLineKind::WOOD, -1);
}
}  // namespace

TEST(power_grid_state_is_fully_written) {
    using Grid = PowerGrid;
    check(!change_is_visible<Grid>(grid_setup, [](Grid&) {}), "an untouched copy matches");
    check(change_is_visible<Grid>(grid_setup, [](Grid& g) { g.capture_station(1, 0); }), "station owner");
    check(change_is_visible<Grid>(grid_setup, [](Grid& g) { g.capture_line(10, 0); }), "line owner");
    check(change_is_visible<Grid>(grid_setup, [](Grid& g) { g.sever_line(10, to_fixed(250.0f), to_fixed(0.0f)); }), "a cut line");
    check(change_is_visible<Grid>(grid_setup, [](Grid& g) { g.sever_line(10, to_fixed(250.0f), to_fixed(0.0f)); g.begin_repair(10, 0); }), "a repair under way");
    check(change_is_visible<Grid>(grid_setup, [](Grid& g) { g.add_structure_demand(1, Amount::from_int(5)); }), "structure demand");
    check(change_is_visible<Grid>(grid_setup, [](Grid& g) { g.add_node(node(3, PowerNodeKind::JUNCTION, 5.0f, 5.0f, -1)); }), "a new node");
}

TEST(port_network_state_is_fully_written) {
    using Net = PortNetwork;
    const auto setup = [](Net& n) {
        Port port;
        port.id = 4; port.x = to_fixed(10.0f); port.y = to_fixed(20.0f);
        n.add(port);
    };
    check(!change_is_visible<Net>(setup, [](Net&) {}), "an untouched copy matches");
    check(change_is_visible<Net>(setup, [](Net& n) { n.set_owner(4, 1); }), "port owner");
    check(change_is_visible<Net>(setup, [](Net& n) { n.mutable_port(4)->hp -= to_amount(1.0f); }), "port hit points");
    check(change_is_visible<Net>(setup, [](Net& n) { n.mutable_port(4)->destroyed = true; }), "ruins");
    check(change_is_visible<Net>(setup, [](Net& n) { n.mutable_port(4)->claimant = 2; }), "claimant");
    check(change_is_visible<Net>(setup, [](Net& n) { n.mutable_port(4)->hold_ticks = 99; }), "capture progress");
}

TEST(control_point_reinforcement_and_requisition_state_are_fully_written) {
    using Battle = ControlPointBattle;
    const auto battle_setup = [](Battle& b) {
        b.begin({ControlPointDefinition{to_fixed(0.0f), to_fixed(0.0f), to_fixed(30.0f)}}, FactionId::ELITE_PRECISION,
                FactionId::MASS_WARFARE, 1200);
    };
    check(!change_is_visible<Battle>(battle_setup, [](Battle&) {}), "battle: untouched matches");
    check(change_is_visible<Battle>(battle_setup, [](Battle& b) {
        for_ms(1000, [&b] { b.update({ControlPointUnitPresence{FactionId::ELITE_PRECISION, to_fixed(1.0f), to_fixed(1.0f)}}); });
    }), "a point being captured");
    check(change_is_visible<Battle>(battle_setup, [](Battle& b) { b.reset(); }), "a reset battle");

    using Delivery = ReinforcementDelivery;
    const auto delivery_setup = [](Delivery& d) { d.configure(to_fixed(0.0f), to_fixed(0.0f), to_fixed(100.0f), FactionId::ELITE_PRECISION); };
    check(!change_is_visible<Delivery>(delivery_setup, [](Delivery&) {}), "delivery: untouched matches");
    check(change_is_visible<Delivery>(delivery_setup, [](Delivery& d) { d.select_airfield(to_fixed(10.0f), to_fixed(10.0f)); }), "selected airfield");
    check(change_is_visible<Delivery>(delivery_setup, [](Delivery& d) { d.reject("no airfield"); }), "rejection reason");

    using Requisitions = RequisitionManager;
    const auto none = [](Requisitions&) {};
    check(!change_is_visible<Requisitions>(none, [](Requisitions&) {}), "requisition: untouched matches");
    check(change_is_visible<Requisitions>(none, [](Requisitions& r) {
        r.add_requisition_order(FactionId::MASS_WARFARE, UnitType::MASS_SWARM_TANK, rts::to_fixed(5.0f), rts::to_fixed(6.0f), INVALID_ENTITY);
    }), "a requisition order");
}

TEST(road_terrain_and_territory_state_are_fully_written) {
    using Roads = RoadNetwork;
    const auto none_roads = [](Roads&) {};
    check(change_is_visible<Roads>(none_roads, [](Roads& r) { r.add_completed(rts::to_fixed(0.0f), rts::to_fixed(0.0f), rts::to_fixed(100.0f), rts::to_fixed(0.0f), rts::to_fixed(18.0f)); }), "a road");
    check(change_is_visible<Roads>([](Roads& r) { r.queue(7, FactionId::MASS_WARFARE, rts::to_fixed(0.0f), rts::to_fixed(0.0f), rts::to_fixed(100.0f), rts::to_fixed(0.0f), rts::to_fixed(10.0f)); },
                                   [](Roads& r) { for_ms(1000, [&r] { r.update(); }); }), "road build progress");

    using Ground = Terrain;
    const auto none_terrain = [](Ground&) {};
    check(change_is_visible<Ground>(none_terrain, [](Ground& t) { t.set_world_bounds(to_fixed(640.0f), to_fixed(480.0f)); }), "world bounds");

    using Territory = TerritorialControlManager;
    const auto none_territory = [](Territory&) {};
    check(change_is_visible<Territory>(none_territory, [](Territory& t) { t.assign_zone(to_fixed(0.0f), to_fixed(0.0f), to_fixed(50.0f), ZoneType::SEIZUREZONE, FactionId::ELITE_PRECISION); }), "a zone");
    check(change_is_visible<Territory>(none_territory, [](Territory& t) { t.add_installation(to_fixed(5.0f), to_fixed(5.0f), InstallationType::AIRFIELD, FactionId::MASS_WARFARE); }), "an installation");
    check(change_is_visible<Territory>(none_territory, [](Territory& t) { t.assign_capability(Entity{12}, SeizureCapability::SEIZURE); }), "a unit capability");

    // Capability tables are unordered maps; the bytes must not depend on their order.
    Territory forward, backward;
    for (const EntityId id : {3u, 900u, 17u, 4096u}) forward.assign_capability(Entity{id}, SeizureCapability::RECON);
    for (const EntityId id : {4096u, 17u, 900u, 3u}) backward.assign_capability(Entity{id}, SeizureCapability::RECON);
    check(bytes_of(forward) == bytes_of(backward), "capabilities are written in id order, not bucket order");
}

TEST(logistics_pathfinding_spatial_and_vision_state_are_fully_written) {
    // Archived sightings live in the manager; live ones are components (S13).
    ComponentManager components_a, components_b;
    LogisticsManager blank, archived;
    blank.set_component_manager(&components_a);
    archived.set_component_manager(&components_b);
    check(bytes_of(blank) == bytes_of(archived), "two blank managers match");
    archived.update_intelligence(9, to_fixed(1.0f), to_fixed(2.0f), 50);
    check(bytes_of(blank) == bytes_of(archived), "a live sighting is a component, not manager state");
    archived.archive_intelligence(9);
    const auto first = bytes_of(archived);
    check(bytes_of(blank) != first, "an archived sighting");
    archived.update_intelligence(9, to_fixed(3.0f), to_fixed(2.0f), 60);
    archived.archive_intelligence(9);
    check(bytes_of(archived) != first, "a newer archived sighting");

    const auto grid = [] { return Pathfinding(40, 40, Fixed::one(), Fixed::from_int(-20), Fixed::from_int(-20)); };
    Pathfinding base = grid(), blocked = grid(), costly = grid(), warmed = grid();
    blocked.set_cell(3, 3, false);
    costly.set_traversal_cost(4, 4, to_fixed(2.5f));
    warmed.prewarm_flow_field(Fixed::from_int(10), Fixed::from_int(10));
    check(bytes_of(base) != bytes_of(blocked), "a blocked cell");
    check(bytes_of(base) != bytes_of(costly), "a traversal cost");
    check(bytes_of(base) == bytes_of(warmed), "the flow-field cache is a pure memo and is not state");
    check(warmed.cached_flow_field_count() == 1, "(and the field really was cached)");

    SpatialGrid cells_a(to_fixed(100.0f)), cells_b(to_fixed(100.0f));
    for (const EntityId id : {1u, 2u, 3u}) cells_a.insert(id, fx(static_cast<float>(id) * 250.0f), fx(0.0f));
    for (const EntityId id : {3u, 1u, 2u}) cells_b.insert(id, fx(static_cast<float>(id) * 250.0f), fx(0.0f));
    check(bytes_of(cells_a) == bytes_of(cells_b), "cells are written in key order, whatever order they were created in");
    SpatialGrid moved(to_fixed(100.0f));
    for (const EntityId id : {1u, 2u, 3u}) moved.insert(id, fx(static_cast<float>(id) * 250.0f), fx(0.0f));
    moved.update(2, fx(10.0f), fx(10.0f));
    check(bytes_of(cells_a) != bytes_of(moved), "a unit moving changes the index");

    VisionMap clear_map, seen_map;
    clear_map.configure(Fixed::from_int(1000), Fixed::from_int(1000));
    seen_map.configure(Fixed::from_int(1000), Fixed::from_int(1000));
    check(bytes_of(clear_map) == bytes_of(seen_map), "two blank maps match");
    seen_map.reveal(FactionId::ELITE_PRECISION, Fixed::zero(), Fixed::zero(), Fixed::from_int(300), Fixed::from_int(2));
    check(bytes_of(clear_map) != bytes_of(seen_map), "what a side can see");
    seen_map.clear();
    check(bytes_of(clear_map) == bytes_of(seen_map), "and clearing it returns to blank");
}

TEST(sub_manager_state_is_in_the_full_simulation_hash) {
    const auto hash_after = [](const std::function<void(Simulation&)>& change) {
        Simulation simulation;
        simulation.start();
        simulation.enable_ai(false);
        change(simulation);
        return simulation.full_state_hash();
    };
    const auto reference = hash_after([](Simulation&) {});
    check(hash_after([](Simulation&) {}) == reference, "an untouched match repeats");
    check(hash_after([](Simulation& s) { s.power_grid().add_node(node(1, PowerNodeKind::STATION, 0.0f, 0.0f, -1)); }) != reference, "power grid");
    check(hash_after([](Simulation& s) { Port p; p.id = 1; s.port_network().add(p); }) != reference, "ports");
    check(hash_after([](Simulation& s) { s.pathfinding().set_cell(5, 5, false); }) != reference, "ground pathfinding grid");
    check(hash_after([](Simulation& s) { s.naval_pathfinding().set_cell(5, 5, false); }) != reference, "naval pathfinding grid");
    check(hash_after([](Simulation& s) { s.territorial_control().assign_zone(to_fixed(0.0f), to_fixed(0.0f), to_fixed(40.0f), ZoneType::SEIZUREZONE, FactionId::ELITE_PRECISION); }) != reference, "territory");
    check(hash_after([](Simulation& s) { s.logistics_manager().update_intelligence(8, to_fixed(1.0f), to_fixed(1.0f), 1); s.logistics_manager().archive_intelligence(8); }) != reference, "logistics");
    check(hash_after([](Simulation& s) { s.requisition_manager().add_requisition_order(FactionId::MASS_WARFARE, UnitType::MASS_SWARM_TANK, rts::to_fixed(1.0f), rts::to_fixed(1.0f), INVALID_ENTITY); }) != reference, "requisition");
    check(hash_after([](Simulation& s) { s.spatial_grid().insert(777, fx(1.0f), fx(1.0f)); }) != reference, "spatial index");
}

TEST(an_ai_match_has_identical_full_hashes_on_every_checkpoint) {
    const auto play = [](std::vector<uint64_t>& hashes) {
        Simulation simulation;
        simulation.start();
        simulation.enable_ai(true);
        for (int tick = 1; tick <= 400; ++tick) {
            simulation.step();
            if (tick % 25 == 0) hashes.push_back(simulation.full_state_hash());
        }
    };
    std::vector<uint64_t> first, second;
    play(first);
    play(second);
    check(first == second, "the same match gives the same full-state hash at every checkpoint");
    check(first.front() != first.back(), "and it really is changing");
}

TEST(spatial_queries_return_ascending_ids_whatever_the_arrival_order) {
    // Several entities in one cell and several cells, arriving in different orders.
    const std::vector<EntityId> ids{40, 7, 300, 12, 99, 5, 61, 1000, 2};
    const auto build = [&ids](bool reverse, bool move_some) {
        SpatialGrid grid(to_fixed(100.0f));
        std::vector<EntityId> order = ids;
        if (reverse) std::reverse(order.begin(), order.end());
        for (const EntityId id : order) grid.insert(id, fx(static_cast<float>(id % 3) * 150.0f + 10.0f), fx(static_cast<float>(id % 2) * 150.0f));
        if (move_some) {  // leave and re-enter a cell: a different history, the same positions
            for (const EntityId id : {7u, 12u, 99u}) {
                grid.update(id, fx(5000.0f), fx(5000.0f));
                grid.update(id, fx(static_cast<float>(id % 3) * 150.0f + 10.0f), fx(static_cast<float>(id % 2) * 150.0f));
            }
        }
        return grid;
    };
    const auto a = build(false, false), b = build(true, false), c = build(false, true);
    const auto all = a.query_all();
    check(all == b.query_all() && all == c.query_all(), "query_all does not depend on arrival history");
    check(std::is_sorted(all.begin(), all.end()), "query_all is ascending");
    check(all.size() == ids.size(), "and holds everything once");
    const auto ra = a.query_in_region(to_fixed(150.0f), to_fixed(75.0f), to_fixed(400.0f));
    check(ra == b.query_in_region(to_fixed(150.0f), to_fixed(75.0f), to_fixed(400.0f)) && ra == c.query_in_region(to_fixed(150.0f), to_fixed(75.0f), to_fixed(400.0f)),
          "query_in_region does not depend on arrival history");
    check(std::is_sorted(ra.begin(), ra.end()) && !ra.empty(), "query_in_region is ascending");
    check(bytes_of(a) == bytes_of(b) && bytes_of(a) == bytes_of(c), "so the index's saved bytes do not either");
}
