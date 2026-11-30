#include <stdexcept>
#include <vector>

#include "production/production_manager.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

std::vector<uint8_t> bytes_of(const ProductionState& state) {
    mow::sim::ByteWriter out;
    write_production_state(out, state);
    return out.data();
}

ResourceNode node(float x, float y, ResourceNode::Type type = ResourceNode::Type::METAL) {
    return ResourceNode{fx(x), fx(y), Amount::from_int(1000), Amount::from_int(1000), type, false};
}

// A manager with something in every table, so a round trip has work to do.
void populate(ProductionManager& manager) {
    manager.add_resource_node(70, node(10.0f, 20.0f));
    manager.add_resource_node(5, node(-4.0f, 9.5f, ResourceNode::Type::ENERGY));
    Storage storage{};
    storage.metal_capacity = Amount::from_int(500);
    storage.tactical.materials = {Amount::from_int(120), Amount::from_int(500), Amount::from_ratio(3, 2)};
    storage.tactical.fuel = {Amount::from_int(30), Amount::from_int(90)};
    manager.add_storage(900, storage);
    manager.add_production_line(901, ProductionLine{900, {}, Amount::one(), Amount::one(), 0, 2});
    manager.add_faction_production_line(FactionId::MASS_WARFARE, 901);
    manager.add_unit_to_queue(901, FactionId::MASS_WARFARE, UnitType::MASS_SWARM_TANK);
    manager.set_unit_slots(FactionId::MASS_WARFARE, 3);
    manager.add_transport(33, Transport{Fixed::from_int(1), Fixed::from_int(2), Fixed::from_int(3), Fixed::from_int(4),
        Amount::from_int(5), Amount::from_int(6), Amount::from_int(7), Fixed::from_int(8), Transport::State::TO_STORAGE, 900, 901});
    EntityId extractor = 0, found_node = 0;
    manager.find_or_create_extractor(Fixed::from_int(10), Fixed::from_int(20), extractor, found_node);
}
}  // namespace

TEST(production_state_round_trips_byte_for_byte) {
    ProductionManager manager;
    populate(manager);
    const auto written = bytes_of(manager.state());

    ProductionState restored;
    mow::sim::ByteReader reader(written);
    check(read_production_state(reader, restored), "a buffer we wrote reads back");
    check(reader.remaining() == 0, "the whole buffer is consumed");
    check(bytes_of(restored) == written, "writing the restored state gives the same bytes");
    check(restored.production_lines.at(901).queue.size() == 1, "the build queue survives");
    check(restored.production_lines.at(901).queue.front().unit_type == UnitType::MASS_SWARM_TANK, "with its contents");
    check(restored.unit_slots.at(FactionId::MASS_WARFARE) == 3, "unit slots survive");
}

TEST(production_state_rejects_short_and_corrupt_buffers) {
    ProductionManager manager;
    populate(manager);
    const auto written = bytes_of(manager.state());
    for (const size_t keep : {size_t{0}, size_t{3}, written.size() / 2, written.size() - 1}) {
        std::vector<uint8_t> cut(written.begin(), written.begin() + static_cast<std::ptrdiff_t>(keep));
        ProductionState state;
        mow::sim::ByteReader reader(cut);
        check(!read_production_state(reader, state), "a truncated buffer is refused");
    }
    // A huge claimed count must be refused, not allocated.
    std::vector<uint8_t> hostile{0xFF, 0xFF, 0xFF, 0xFF};
    ProductionState state;
    mow::sim::ByteReader reader(hostile);
    check(!read_production_state(reader, state), "an absurd element count is refused");
}

TEST(production_hash_does_not_depend_on_the_order_things_were_added) {
    ProductionManager forward, backward;
    for (EntityId id : {1u, 2u, 3u, 4u}) forward.add_resource_node(id * 1000, node(static_cast<float>(id), 0.0f));
    for (EntityId id : {4u, 3u, 2u, 1u}) backward.add_resource_node(id * 1000, node(static_cast<float>(id), 0.0f));
    check(hash_production_state(forward.state()) == hash_production_state(backward.state()), "insertion order is not part of the state");
    std::vector<EntityId> seen;
    for (const auto& entry : forward.resource_nodes()) seen.push_back(entry.first);
    check((seen == std::vector<EntityId>{1000, 2000, 3000, 4000}), "iteration is in ascending id order");
}

TEST(every_production_field_is_covered_by_the_hash) {
    ProductionManager base;
    populate(base);
    const auto reference = hash_production_state(base.state());
    const auto changed = [&](auto mutate) {
        ProductionManager copy;
        populate(copy);
        mutate(copy.state());
        return hash_production_state(copy.state()) != reference;
    };
    check(!changed([](ProductionState&) {}), "an untouched copy hashes the same");
    check(changed([](ProductionState& s) { s.resource_nodes.at(70).amount -= Amount::one(); }), "node amount");
    check(changed([](ProductionState& s) { s.resource_nodes.erase(5); }), "a node being gone");
    check(changed([](ProductionState& s) { s.extractors.begin()->second.active = false; }), "extractor flag");
    check(changed([](ProductionState& s) { s.next_extractor_id += 1; }), "the extractor id counter");
    check(changed([](ProductionState& s) { s.storages.at(900).tactical.fuel.current += Amount::one(); }), "stored fuel");
    check(changed([](ProductionState& s) { s.storages.at(900).tactical.power.demand_mw = Amount::from_int(4); }), "power demand");
    check(changed([](ProductionState& s) { s.production_lines.at(901).queue.front().done_ticks += 1; }), "build progress");
    check(changed([](ProductionState& s) { s.production_lines.at(901).queue.front().total_ticks += 1; }), "build length");
    check(changed([](ProductionState& s) { s.production_lines.at(901).queue.pop(); }), "a queue entry");
    check(changed([](ProductionState& s) { s.transports.at(33).state = Transport::State::WAITING; }), "transport state");
    check(changed([](ProductionState& s) { s.faction_production_lines[FactionId::ELITE_PRECISION] = 1; }), "faction lines");
    check(changed([](ProductionState& s) { s.unit_slots[FactionId::MASS_WARFARE] = 0; }), "unit slots");
    check(changed([](ProductionState& s) { s.construction_count = 7; }), "construction counter");
    check(changed([](ProductionState& s) { s.completed_constructions.push_back(CompletedConstruction{}); }), "completed jobs");
}

TEST(the_full_simulation_state_covers_production_and_repeats_between_runs) {
    const auto play = [](bool disturb) {
        Simulation simulation;
        simulation.start();
        test_access(simulation).enable_ai(false);
        for (int tick = 0; tick < 40; ++tick) simulation.step();
        if (disturb) test_access(simulation).production_manager().state().next_extractor_id += 1;
        return simulation.full_state_hash();
    };
    check(play(false) == play(false), "two identical runs have the same full-state hash");
    check(play(false) != play(true), "a change inside production changes it");
}
