// Production counted in whole ticks: how long a job takes, what it is charged on each tick, and the
// sites the economy picks.

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "mow/sim/bytes.hpp"
#include "simulation/simulation.hpp"
#include "bridge/orders.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"
#include "support/production_rig.hpp"

using namespace rts;

namespace {

void verify(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

// The old progress bar, in the compiler's single precision.
std::uint32_t old_ticks(float seconds) {
    if (!(seconds > 0.0f)) return 0;
    constexpr float kTickSeconds = 50.0f / 1000.0f;
    float progress = 0.0f;
    for (std::uint32_t tick = 1; tick <= 200000; ++tick) {
        const float fraction = std::min(kTickSeconds / seconds, 1.0f - progress);
        const float after = progress + fraction;
        if (after >= 1.0f - 0.0001f) return tick;
        progress = after;
    }
    return 0;
}

std::uint32_t new_ticks(float seconds) {
    const auto single = legacy::Single::from_bits(std::bit_cast<std::uint32_t>(seconds));
    verify(single.has_value(), "an ordinary number");
    return build_ticks(*single);
}

void same_ticks(float seconds) {
    const std::uint32_t expected = old_ticks(seconds), got = new_ticks(seconds);
    verify(got == expected, std::to_string(seconds) + " s: " + std::to_string(got) + " ticks, not " + std::to_string(expected));
}

constexpr FactionId kSide = FactionId::ELITE_PRECISION;
constexpr EntityId kLine = 5, kStore = 6;

void add_line(ProductionRig& production, Amount materials, Amount fuel) {
    Storage store{};
    store.tactical.materials = {materials, Amount::from_int(100000), Amount::zero()};
    store.tactical.fuel = {fuel, Amount::from_int(100000)};
    production.add_tactical_storage(kStore, store);
    ProductionLine line{};
    line.storage_id = kStore;
    line.max_jobs = 5;
    production.add_production_line(kLine, line);
    production.add_faction_production_line(kSide, kLine);
}

}  // namespace

TEST(a_job_of_any_length_takes_as_many_ticks_as_the_old_progress_bar) {
    // Every 41 ms up to two minutes (past the longest earthworks), then odd and longer builds.
    for (int ms = 1; ms <= 120000; ms += 41) same_ticks(static_cast<float>(ms) / 1000.0f);
    // Computed lengths: the in-between numbers earthworks come out as.
    std::uint32_t state = 12345u;
    for (int round = 0; round < 800; ++round) {
        state = state * 1664525u + 1013904223u;
        same_ticks(6.0f + static_cast<float>(state >> 8) / 199729.0f);
    }
    for (const float seconds : {0.001f, 0.05f, 0.050001f, 7.5f, 22.56f, 90.0f, 300.0f, 599.9f, 1800.0f, 3600.0f}) same_ticks(seconds);
}

TEST(a_length_that_is_not_above_nothing_never_builds_and_the_longest_are_counted_plainly) {
    verify(build_ticks(legacy::Single()) == 0 && build_ticks(legacy::Single::from_int(-3)) == 0, "no ticks");
    verify(build_ticks(legacy::Single::from_int(7200)) == 144000, "two hours is twenty ticks a second");
    ProductionRig production;
    add_line(production, Amount::from_int(1000), Amount::zero());
    ConstructionQueueEntry job{};
    job.type = ConstructionQueueEntry::Type::BUILDING;
    job.faction_id = kSide;
    job.total_cost_metal = Amount::from_int(10);
    job.pays_as_built = true;
    production.add_to_queue(kLine, job);
    for (int tick = 0; tick < 100; ++tick) production.update_all();
    const auto& queue = production.production_lines().at(kLine).queue;
    verify(queue.size() == 1 && queue.front().done_ticks == 0 && production.get_completed_constructions().empty(),
           "a job of no ticks waits for ever");
    verify(production.tactical_resources(kStore)->materials.current == Amount::from_int(1000), "and costs nothing");
}

TEST(a_job_paid_as_built_has_cost_its_exact_share_after_every_tick) {
    ProductionRig production;
    add_line(production, Amount::from_int(1000), Amount::zero());
    verify(production.queue_structure(kLine, kSide, 2), "an airfield: 600 Materials over 720 ticks");
    for (std::uint32_t tick = 1; tick <= 720; ++tick) {
        production.update_all();
        const Amount paid = Amount::from_int(1000) - production.tactical_resources(kStore)->materials.current;
        verify(paid == Amount::from_raw(600000000ll * tick / 720), "600 x ticks / 720, rounded down, at tick " + std::to_string(tick));
    }
    verify(production.production_lines().at(kLine).queue.empty(), "built, having cost 600 exactly");
}

TEST(a_starved_job_waits_without_spending_or_advancing) {
    ProductionRig production;
    // 600 over 720 ticks is 0.833333 on the first tick.
    add_line(production, Amount::from_ratio(1, 2), Amount::zero());
    ConstructionQueueEntry job{};
    job.type = ConstructionQueueEntry::Type::BUILDING;
    job.faction_id = kSide;
    job.total_cost_metal = Amount::from_int(600);
    job.pays_as_built = true;
    job.total_ticks = 720;
    production.add_to_queue(kLine, job);
    for (int tick = 0; tick < 10; ++tick) production.update_all();
    verify(production.production_lines().at(kLine).queue.front().done_ticks == 0, "no work without the first share");
    production.tactical_resources(kStore)->materials.current = Amount::from_raw(833333);
    production.update_all();
    verify(production.production_lines().at(kLine).queue.front().done_ticks == 1 &&
           production.tactical_resources(kStore)->materials.current == Amount::zero(), "then one tick for exactly its share");
}

TEST(of_two_sites_equally_near_a_click_each_rule_keeps_the_one_it_took_before) {
    ProductionRig production;
    const auto node = [](int x, ResourceNode::Type type) {
        return ResourceNode{Fixed::from_int(x), Fixed::zero(), Amount::from_int(10), Amount::from_int(10), type, false};
    };
    production.add_resource_node(20, node(-3, ResourceNode::Type::METAL));
    production.add_resource_node(21, node(3, ResourceNode::Type::METAL));
    production.add_resource_node(31, node(97, ResourceNode::Type::ENERGY));
    production.add_resource_node(30, node(103, ResourceNode::Type::ENERGY));
    const Fixed middle = Fixed::zero();
    verify(production.resource_site_at(middle, middle) == 21, "a site to destroy: the higher id");
    verify(production.fuel_depot_at(Fixed::from_int(100), middle) == 30, "a depot to take: the lower id");
    EntityId extractor = 0, taken = 0;
    verify(production.find_or_create_extractor(middle, middle, extractor, taken) && taken == 20, "a site to work: the lower id");
    // Eight metres is near enough, and a raw unit more is not.
    const Fixed rim = Fixed::from_int(11), beyond = rim + Fixed::from_raw(1);
    verify(production.resource_site_at(rim, middle) == 21 && production.resource_site_at(beyond, middle) == INVALID_ENTITY,
           "the claim radius is exact");
    verify(production.fuel_depot_at(Fixed::from_int(111), middle) == 30 &&
           production.fuel_depot_at(Fixed::from_int(111) + Fixed::from_raw(1), middle) == INVALID_ENTITY, "for depots too");
}

TEST(a_site_order_at_no_place_leaves_the_site_at_the_middle_of_the_map_alone) {
    Simulation simulation;
    simulation.start();
    test_access(simulation).enable_ai(false);
    test_access(simulation).production_manager().add_resource_node(
        900, ResourceNode{Fixed::zero(), Fixed::zero(), Amount::from_int(10), Amount::from_int(10), ResourceNode::Type::METAL, false});
    const EntityId unit = test_access(simulation).create_unit(fx(0.0f), fx(0.0f)).id;
    test_access(simulation).set_unit_faction(unit, kSide);
    verify(simulation.destroy_site_refusal(unit, Fixed::zero(), Fixed::zero()).empty(), "an order for the middle would be taken");
    const double none = std::numeric_limits<double>::quiet_NaN();
    verify(!bridge::destroy_site(simulation, unit, kSide, none, 0.0) && !bridge::destroy_site(simulation, unit, kSide, 0.0, none) &&
               !bridge::destroy_site(simulation, unit, kSide, none, none),
           "no order for a place that is no number");
    simulation.step();
    verify(test_access(simulation).production_manager().resource_nodes().count(900) == 1, "the site stands");
}

TEST(a_job_with_more_work_done_than_it_holds_is_not_read) {
    ProductionRig production;
    add_line(production, Amount::from_int(1000), Amount::zero());
    verify(production.queue_structure(kLine, kSide, 0), "an outpost");
    const auto reads = [](ProductionState state) {
        mow::sim::ByteWriter out;
        write_production_state(out, state);
        mow::sim::ByteReader in(out.data());
        ProductionState back;
        return read_production_state(in, back);
    };
    ProductionState state = production.state();
    verify(reads(state), "a job as it is queued");
    state.production_lines.at(kLine).queue.front().done_ticks = 400;
    verify(!reads(state), "a finished job is not in a queue");
}

TEST(a_sides_starting_stock_and_discount_are_the_exact_figures_in_the_data) {
    const auto& elite = get_faction_start_data().at(FactionId::ELITE_PRECISION);
    verify(elite.start_material == Amount::from_int(5000) && elite.start_energy == Amount::from_int(3000), "stocks");
    verify(elite.unit_cost_discount == Amount::from_ratio(1, 10) && elite.production_bonus_energy == Amount::from_ratio(15, 100),
           "rates to the millionth");
}
