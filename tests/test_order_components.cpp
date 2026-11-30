// Standing orders as components: how long each lasts, and what a save makes of them.
#include <stdexcept>
#include <vector>

#include "mow/sim/bytes.hpp"
#include "simulation/component_state.hpp"
#include "simulation/order_state.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "ecs/components/capabilities.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

EntityId unit(Simulation& s, float x, UnitType type) {
    const int id = test_access(s).create_unit_with_type(fx(x), fx(0.0f), type, FactionId::INDUSTRIAL_EXPERIMENTAL);
    check(id >= 0, "a unit");
    return static_cast<EntityId>(id);
}

std::vector<uint8_t> saved(const Simulation& s) {
    mow::sim::ByteWriter out;
    s.write_full_state(out);
    return out.data();
}

void give_every_order(ComponentManager& c, EntityId id) {
    const Position here{fx(1.0f), fx(2.0f), fx(0.0f)};
    c.add_component(id, MoveTarget{here, here});
    c.add_component(id, MoveQueue{{MoveTarget{here, here}}});
    c.add_component(id, PatrolOrder{here, here, false});
    c.add_component(id, ReconFlight{fx(3.0f), fx(4.0f), 100});
    c.add_component(id, FerryFlight{false, true});
    c.add_component(id, AirOrbit{fx(1.0f), fx(2.0f), mow::sim::Angle::zero(), fx(800.0f)});
    c.add_component(id, EngineerBuilds{{PendingBuild{100, here, here, true}}});
}
}  // namespace

TEST(ending_a_unit_takes_its_orders_but_leaves_its_flight_plan_and_builds_to_their_systems) {
    Simulation s;
    s.start();
    test_access(s).enable_ai(false);
    const EntityId ended = unit(s, 0.0f, UnitType::INDUSTRIAL_ENGINEERING);
    unit(s, 500.0f, UnitType::INDUSTRIAL_MBT);
    give_every_order(test_access(s).component_manager(), ended);
    test_access(s).destroy_unit(ended);

    const ComponentManager& c = test_access(s).component_manager();
    // (A unit's capability list is never taken off: it lasted the match when it was territory's table.)
    const ComponentMask kept = component_mask<UnitCapabilities>();
    check(c.get_mask(ended) == (component_mask<ReconFlight>() | component_mask<EngineerBuilds>() | kept),
          "of its orders only the flight plan and the builds are left on the ended entity");
    const OrderState held = collect_orders(c, s.placed_builds());
    check(held.recon_flights.contains(ended) && held.pending_builds.contains(ended) && held.move_targets.empty() &&
              held.queued_moves.empty() && held.patrol_orders.empty() && held.ferry_flights.empty() && held.air_orbits.empty(),
          "and the order tables of a save say the same");
    check(unserialized_component_mask(c) == 0, "every component left is one a save writes");

    // A save made in this window holds an order for an entity that no longer exists, and reads back.
    Simulation loaded;
    check(loaded.read_full_state(saved(s), s.full_state_hash()), loaded.load_error().c_str());
    check(saved(loaded) == saved(s), "and writes the same bytes again");

    s.step();
    loaded.step();
    check(c.get_mask(ended) == kept, "their systems take them off on the next tick");
    check(s.full_state_hash() == loaded.full_state_hash(), "and the loaded match does the same");
}

TEST(every_order_component_is_part_of_the_full_state_and_round_trips) {
    Simulation s;
    s.start();
    test_access(s).enable_ai(false);
    const EntityId holder = unit(s, 0.0f, UnitType::INDUSTRIAL_ENGINEERING);
    const uint64_t bare = s.full_state_hash();
    give_every_order(test_access(s).component_manager(), holder);
    Simulation loaded;
    check(loaded.read_full_state(saved(s), s.full_state_hash()), loaded.load_error().c_str());
    check(test_access(loaded).component_manager().get_mask(holder) == test_access(s).component_manager().get_mask(holder),
          "the loaded entity has the same components");
    const auto drops = [&](auto remove) {
        Simulation other;
        check(other.read_full_state(saved(s)), "a copy");
        remove(test_access(other).component_manager());
        return other.full_state_hash() != s.full_state_hash() && other.full_state_hash() != bare;
    };
    check(drops([&](ComponentManager& c) { c.remove_component<MoveTarget>(holder); }), "the move target is hashed");
    check(drops([&](ComponentManager& c) { c.remove_component<MoveQueue>(holder); }), "the queue");
    check(drops([&](ComponentManager& c) { c.remove_component<PatrolOrder>(holder); }), "the patrol");
    check(drops([&](ComponentManager& c) { c.remove_component<ReconFlight>(holder); }), "the recon flight");
    check(drops([&](ComponentManager& c) { c.remove_component<FerryFlight>(holder); }), "the ferry flight");
    check(drops([&](ComponentManager& c) { c.remove_component<AirOrbit>(holder); }), "the orbit");
    check(drops([&](ComponentManager& c) { c.remove_component<EngineerBuilds>(holder); }), "the builds");
}

TEST(an_order_section_naming_an_impossible_entity_is_refused) {
    OrderState orders;
    orders.air_orbits[kMostEntityIds] = AirOrbit{fx(1.0f), fx(2.0f), mow::sim::Angle::zero(), fx(800.0f)};
    mow::sim::ByteWriter out;
    write_order_state(out, orders);
    mow::sim::ByteReader in(out.data());
    OrderState read;
    check(!read_order_state(in, read), "no table is made for an id no match could have handed out");
}

TEST(a_large_component_keeps_its_place_and_is_copied_whole) {
    // A ferry flight (it holds a 2 KB approach table) is stored in a block of its own.
    ComponentManager store;
    FerryFlight flight;
    flight.parking_slot = 4;
    flight.approach.emplace(fx(-2000.0f), fx(3000.0f), fx_angle(1.2f), fx(40.0f), fx(-60.0f), fx(90.0f));
    store.add_component(7, flight);
    FerryFlight* first = store.get_component<FerryFlight>(7);
    check(first && first->parking_slot == 4 && first->approach.has_value(), "stored whole");
    for (EntityId id = 8; id < 600; ++id) store.add_component(id, FerryFlight{});
    flight.parking_slot = 5;
    store.add_component(7, flight);
    check(store.get_component<FerryFlight>(7) == first && first->parking_slot == 5,
          "replacing it, or adding others, does not move it");
    store.remove_component<FerryFlight>(7);
    check(!store.get_component<FerryFlight>(7), "removed");
    std::size_t left = 0;
    for (const EntityId id : store.view<FerryFlight>()) left += id >= 8 ? 1u : 1000u;
    check(left == 592, "and the view no longer has it");
}
