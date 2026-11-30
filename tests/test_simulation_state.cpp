#include <functional>
#include <stdexcept>
#include <vector>

#include "ecs/entity.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

std::vector<uint8_t> bytes_of(const EntityManager& manager) {
    mow::sim::ByteWriter out;
    manager.write(out);
    return out.data();
}

// A fresh match with no AI and one tank each, so the hash has something in it.
void start_match(Simulation& simulation) {
    simulation.start();
    test_access(simulation).enable_ai(false);
    test_access(simulation).create_unit_with_type(fx(0.0f), fx(0.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION);
    test_access(simulation).create_unit_with_type(fx(50.0f), fx(0.0f), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
}
}  // namespace

TEST(entity_allocator_round_trips_including_free_list_and_order) {
    EntityManager manager;
    std::vector<Entity> made;
    for (int i = 0; i < 6; ++i) made.push_back(manager.create_entity());
    manager.destroy_entity(made[1]);  // swap-and-pop reorders the live list
    manager.destroy_entity(made[4]);
    const auto written = bytes_of(manager);

    EntityManager restored;
    mow::sim::ByteReader reader(written);
    check(restored.read(reader), "a buffer we wrote reads back");
    check(reader.remaining() == 0, "the whole buffer is consumed");
    check(bytes_of(restored) == written, "writing the restored allocator gives the same bytes");
    check(restored.get_entities() == manager.get_entities(), "live ids keep their order");
    check(restored.create_entity().id == manager.create_entity().id, "the next id handed out is the same");
    check(restored.create_entity().id == manager.create_entity().id, "and the one after, from the free list");
}

TEST(entity_allocator_refuses_short_and_hostile_buffers) {
    EntityManager manager;
    for (int i = 0; i < 4; ++i) manager.create_entity();
    const auto written = bytes_of(manager);
    for (const size_t keep : {size_t{0}, size_t{3}, written.size() - 1}) {
        std::vector<uint8_t> cut(written.begin(), written.begin() + static_cast<std::ptrdiff_t>(keep));
        EntityManager target;
        mow::sim::ByteReader reader(cut);
        check(!target.read(reader), "a truncated buffer is refused");
    }
    std::vector<uint8_t> hostile{1, 1, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF};
    EntityManager target;
    target.create_entity();
    mow::sim::ByteReader reader(hostile);
    check(!target.read(reader), "an absurd entity count is refused");
    check(target.entity_count() == 1, "and a refused read leaves the allocator untouched");
}

TEST(id_recycling_order_is_part_of_the_allocator_state) {
    EntityManager a, b;
    std::vector<Entity> ea, eb;
    for (int i = 0; i < 3; ++i) { ea.push_back(a.create_entity()); eb.push_back(b.create_entity()); }
    a.destroy_entity(ea[0]); a.destroy_entity(ea[1]);
    b.destroy_entity(eb[1]); b.destroy_entity(eb[0]);
    check(bytes_of(a) != bytes_of(b), "freeing in a different order is a different state (it changes which id is reused)");
}

TEST(full_simulation_hash_covers_the_simulations_own_state) {
    const auto hash_after = [](const std::function<void(Simulation&)>& change) {
        Simulation simulation;
        start_match(simulation);
        change(simulation);
        return simulation.full_state_hash();
    };
    const auto reference = hash_after([](Simulation&) {});
    check(hash_after([](Simulation&) {}) == reference, "an untouched match repeats");
    check(hash_after([](Simulation& s) { s.step(); }) != reference, "the tick counter");
    check(hash_after([](Simulation& s) { test_access(s).enable_ai(true); }) != reference, "the AI switch");
    check(hash_after([](Simulation& s) { test_access(s).set_unit_cap_per_player(7); }) != reference, "the unit cap");
    check(hash_after([](Simulation& s) { test_access(s).set_forces_by_transport(true); }) != reference, "transport rule");
    check(hash_after([](Simulation& s) { test_access(s).set_ground_fuel_burn(true); }) != reference, "fuel burn rule");
    check(hash_after([](Simulation& s) { check(test_access(s).set_landing_zone(FactionId::MASS_WARFARE, Fixed::from_int(20), Fixed::from_int(20)), "the zone was accepted"); }) != reference, "a landing zone");
    check(hash_after([](Simulation& s) { check(test_access(s).configure_transport_route(FactionId::MASS_WARFARE, Simulation::GroundTransport::ROAD, Fixed::zero(), Fixed::zero(), Fixed::from_int(200), Fixed::zero()), "the route was accepted"); }) != reference, "a transport route");
    check(hash_after([](Simulation& s) { test_access(s).create_unit_with_type(fx(9.0f), fx(9.0f), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE); }) != reference, "who exists");
    check(hash_after([](Simulation& s) {
        const auto id = static_cast<EntityId>(test_access(s).create_unit_with_type(fx(9.0f), fx(9.0f), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE));
        s.issue_commands({id}, FactionId::MASS_WARFARE, CommandType::MOVE, fx(5.0f), fx(5.0f));
    }) != hash_after([](Simulation& s) {
        test_access(s).create_unit_with_type(fx(9.0f), fx(9.0f), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
    }), "an order given");
}

TEST(a_match_replayed_from_the_same_commands_has_the_same_full_hash_every_tick) {
    const auto play = [](std::vector<uint64_t>& hashes) {
        Simulation simulation;
        start_match(simulation);
        const auto unit = simulation.get_state().entity_ids.front();
        simulation.issue_commands({unit}, FactionId::ELITE_PRECISION, CommandType::MOVE, fx(30.0f), fx(10.0f));
        for (int tick = 0; tick < 120; ++tick) {
            simulation.step();
            hashes.push_back(simulation.full_state_hash());
        }
    };
    std::vector<uint64_t> first, second;
    play(first);
    play(second);
    check(first == second, "same start and same orders give identical hashes on every tick");
    bool moved = false;
    for (size_t i = 1; i < first.size(); ++i) moved = moved || first[i] != first[i - 1];
    check(moved, "and the hash is actually changing as the match runs");
}

// The digest of the parts that decide a match: FNV-1a over each figure as a 64-bit whole number,
// low byte first, with Fixed and Amount figures as their raw counts. Written out here for a world
// small enough to list, so that it can never again depend on how a build lays a number out.
TEST(the_match_digest_mixes_figures_not_the_bytes_that_hold_them) {
    Simulation simulation;
    simulation.start();
    test_access(simulation).enable_ai(false);
    const EntityId unit = test_access(simulation).create_unit(Fixed::from_ratio(3, 2), Fixed::from_ratio(-9, 4)).id;
    const std::int64_t figures[] = {
        0,                                   // the tick
        static_cast<std::int64_t>(unit), 0,  // the one entity and its side
        98304, -147456,                      // its place: 1.5 and -2.25 in 65536ths
        100000000, 0,                        // 100 hit points in millionths, alive
        -1, 0,                               // no result, no reason
        0, 0, 0, 0, 0, 0,                    // key sites held and ticks held, for three sides
    };
    std::uint64_t expected = 1469598103934665603ull;
    for (const std::int64_t figure : figures) {
        for (int byte = 0; byte < 8; ++byte) {
            expected ^= (static_cast<std::uint64_t>(figure) >> (byte * 8)) & 255u;
            expected *= 1099511628211ull;
        }
    }
    check(simulation.state_hash() == expected, "the digest of one unit");
}
