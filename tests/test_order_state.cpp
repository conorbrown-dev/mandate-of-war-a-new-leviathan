#include <stdexcept>
#include <vector>

#include "simulation/order_state.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

std::vector<uint8_t> bytes_of(const OrderState& state) {
    mow::sim::ByteWriter out;
    write_order_state(out, state);
    return out.data();
}

MoveTarget move(float x, float y) { return MoveTarget{Position{fx(x), fx(y), fx(0.0f)}, Position{fx(x + 1.0f), fx(y + 1.0f), fx(0.0f)}}; }

OrderState sample() {
    OrderState s;
    s.move_targets[7] = move(10.0f, 20.0f);
    s.move_targets[2] = move(-5.0f, 5.0f);
    s.queued_moves[7] = {move(1.0f, 2.0f), move(3.0f, 4.0f), move(5.0f, 6.0f)};
    s.patrol_orders[9] = PatrolOrder{Position{fx(0), fx(0), fx(0)}, Position{fx(100), fx(50), fx(0)}, true};
    ReconFlight recon;
    recon.x = fx(3.0f); recon.y = fx(4.0f); recon.loiter_ticks_left = 5; recon.on_station = true; recon.next_leg_tick = 99; recon.leg = 2;
    s.recon_flights[31] = recon;
    FerryFlight ferry;
    ferry.sortie = true; ferry.taxiing = true; ferry.parking_slot = 3; ferry.taxi_leg = 2;
    ferry.airfield_x = fx(40.0f); ferry.airfield_y = fx(-60.0f);
    ferry.approach.emplace(fx(-2000.0f), fx(3000.0f), fx_angle(1.2f), fx(40.0f), fx(-60.0f), fx(90.0f));
    for (int tick = 0; tick < 80; ++tick) ferry.approach->advance();   // 4 s of flight
    s.ferry_flights[32] = ferry;
    s.ferry_flights[33] = FerryFlight{};  // no approach yet
    s.air_orbits[31] = AirOrbit{fx(1.0f), fx(2.0f), fx_angle(0.5f), fx(800.0f)};
    s.placed_builds = {PlacedBuild{7, 102, Position{fx(10), fx(20), fx(0)}}, PlacedBuild{7, 100, Position{fx(30), fx(40), fx(0)}}};
    s.pending_builds[7] = {PendingBuild{102, Position{fx(10), fx(20), fx(0)}, Position{fx(5), fx(20), fx(0)}, true}, PendingBuild{100, Position{fx(30), fx(40), fx(0)}, Position{}, false}};
    return s;
}
}  // namespace

TEST(order_state_round_trips_byte_for_byte) {
    const auto written = bytes_of(sample());
    OrderState restored;
    mow::sim::ByteReader reader(written);
    check(read_order_state(reader, restored), "a buffer we wrote reads back");
    check(reader.remaining() == 0, "the whole buffer is consumed");
    check(bytes_of(restored) == written, "writing the restored state gives the same bytes");
    check(restored.queued_moves.at(7).size() == 3 && restored.queued_moves.at(7)[2].arrival.x == fx(5.0f), "queued waypoints keep their order");
    check(restored.ferry_flights.at(32).approach.has_value() && !restored.ferry_flights.at(33).approach.has_value(), "an approach is present only where it was");
}

TEST(a_restored_approach_flies_on_exactly_as_the_original_would) {
    OrderState original = sample();
    OrderState restored;
    const auto written = bytes_of(original);
    mow::sim::ByteReader reader(written);
    check(read_order_state(reader, restored), "reads back");
    auto& a = *original.ferry_flights.at(32).approach;
    auto& b = *restored.ferry_flights.at(32).approach;
    for (int step = 0; step < 400; ++step) {
        a.advance();
        b.advance();
        check(a.pose.x == b.pose.x && a.pose.y == b.pose.y && a.pose.altitude == b.pose.altitude &&
              a.pose.heading == b.pose.heading && a.pose.speed == b.pose.speed && a.pose.finished == b.pose.finished,
              "the restored flight stays in step with the original");
    }
}

TEST(order_state_refuses_short_and_hostile_buffers) {
    const auto written = bytes_of(sample());
    for (const size_t keep : {size_t{0}, size_t{2}, size_t{40}, written.size() / 2, written.size() - 1}) {
        std::vector<uint8_t> cut(written.begin(), written.begin() + static_cast<std::ptrdiff_t>(keep));
        OrderState state;
        mow::sim::ByteReader reader(cut);
        check(!read_order_state(reader, state), "a truncated buffer is refused");
    }
    std::vector<uint8_t> hostile{0xFF, 0xFF, 0xFF, 0xFF};
    OrderState state;
    mow::sim::ByteReader reader(hostile);
    check(!read_order_state(reader, state), "an absurd order count is refused");
}

TEST(order_state_does_not_depend_on_insertion_order) {
    OrderState forward, backward;
    for (const EntityId id : {4u, 1u, 8u}) forward.move_targets[id] = move(static_cast<float>(id), 0.0f);
    for (const EntityId id : {8u, 4u, 1u}) backward.move_targets[id] = move(static_cast<float>(id), 0.0f);
    check(bytes_of(forward) == bytes_of(backward), "insertion order is not part of the state");
    std::vector<EntityId> seen;
    for (const auto& entry : forward.move_targets) seen.push_back(entry.first);
    check((seen == std::vector<EntityId>{1, 4, 8}), "iteration is in ascending id order");
}

TEST(every_order_field_is_covered_by_the_bytes) {
    const auto reference = bytes_of(sample());
    const auto changed = [&](auto mutate) {
        auto s = sample();
        mutate(s);
        return bytes_of(s) != reference;
    };
    check(!changed([](OrderState&) {}), "an untouched copy matches");
    check(changed([](OrderState& s) { s.move_targets.at(7).arrival.x += Fixed::one(); }), "move arrival");
    check(changed([](OrderState& s) { s.move_targets.at(7).strategic_route.y += Fixed::one(); }), "move route");
    check(changed([](OrderState& s) { s.move_targets.erase(2); }), "a move being gone");
    check(changed([](OrderState& s) { s.queued_moves.at(7).pop_front(); }), "queued waypoint");
    check(changed([](OrderState& s) { std::swap(s.queued_moves.at(7)[0], s.queued_moves.at(7)[1]); }), "waypoint order");
    check(changed([](OrderState& s) { s.patrol_orders.at(9).returning = false; }), "patrol direction");
    check(changed([](OrderState& s) { s.patrol_orders.at(9).destination.x += Fixed::one(); }), "patrol destination");
    check(changed([](OrderState& s) { s.recon_flights.at(31).loiter_ticks_left += 1; }), "recon loiter");
    check(changed([](OrderState& s) { s.recon_flights.at(31).leaving = true; }), "recon leaving");
    check(changed([](OrderState& s) { s.recon_flights.at(31).leg += 1; }), "recon leg");
    check(changed([](OrderState& s) { s.recon_flights.at(31).next_leg_tick += 1; }), "recon next leg");
    check(changed([](OrderState& s) { s.ferry_flights.at(32).landed = true; }), "ferry landed");
    check(changed([](OrderState& s) { s.ferry_flights.at(32).parking_slot = 4; }), "ferry slot");
    check(changed([](OrderState& s) { s.ferry_flights.at(32).taxi_leg += 1; }), "ferry taxi leg");
    check(changed([](OrderState& s) { s.ferry_flights.at(32).airfield_x += Fixed::one(); }), "ferry airfield");
    check(changed([](OrderState& s) { s.ferry_flights.at(32).approach->advance(); }), "ferry approach progress");
    check(changed([](OrderState& s) { s.ferry_flights.at(32).approach.reset(); }), "ferry approach existing");
    check(changed([](OrderState& s) { s.ferry_flights.at(33).leaving = true; }), "ferry leaving");
    check(changed([](OrderState& s) { s.air_orbits.at(31).angle = s.air_orbits.at(31).angle + mow::sim::Angle::from_raw(1u); }), "orbit angle");
    check(changed([](OrderState& s) { s.air_orbits.at(31).radius += Fixed::one(); }), "orbit radius");
    check(changed([](OrderState& s) { s.placed_builds.pop_back(); }), "a placed build");
    check(changed([](OrderState& s) { s.placed_builds[0].target.y += Fixed::one(); }), "a placed build's site");
    check(changed([](OrderState& s) { s.placed_builds[1].engineer = 8; }), "who placed it");
    check(changed([](OrderState& s) { s.pending_builds.at(7).front().build_type = 101; }), "build type");
    check(changed([](OrderState& s) { s.pending_builds.at(7).front().target.x += Fixed::one(); }), "build site");
    check(changed([](OrderState& s) { s.pending_builds.at(7).front().approach.y += Fixed::one(); }), "build approach");
    check(changed([](OrderState& s) { s.pending_builds.at(7)[1].started = true; }), "build started");
    check(changed([](OrderState& s) { s.pending_builds.at(7).pop_front(); }), "a build done");
    check(changed([](OrderState& s) { std::swap(s.pending_builds.at(7)[0], s.pending_builds.at(7)[1]); }), "build order");
}

TEST(standing_orders_are_part_of_the_full_simulation_hash) {
    Simulation a, b;
    for (Simulation* simulation : {&a, &b}) {
        simulation->start();
        test_access(*simulation).enable_ai(false);
    }
    const auto unit_a = static_cast<EntityId>(test_access(a).create_unit_with_type(fx(0.0f), fx(0.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
    const auto unit_b = static_cast<EntityId>(test_access(b).create_unit_with_type(fx(0.0f), fx(0.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
    check(a.full_state_hash() == b.full_state_hash(), "two identical matches agree");
    a.issue_commands({unit_a}, FactionId::ELITE_PRECISION, CommandType::MOVE, fx(120.0f), fx(80.0f));
    b.issue_commands({unit_b}, FactionId::ELITE_PRECISION, CommandType::MOVE, fx(120.0f), fx(80.0f));
    for (int tick = 0; tick < 3; ++tick) { a.step(); b.step(); }
    check(test_access(a).component_manager().get_component<MoveTarget>(unit_a) != nullptr, "the move order is standing state");
    check(a.full_state_hash() == b.full_state_hash(), "the same orders give the same hash");
    test_access(b).component_manager().remove_component<MoveTarget>(unit_b);
    check(a.full_state_hash() != b.full_state_hash(), "dropping a standing order changes the hash");
}
