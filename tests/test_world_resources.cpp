// Every resource of the world (simulation/world.hpp) says how it stands with saves and the
// full-state hash. This walks the list and holds each to what it says. A resource added to the
// list fails here until there is a way to change it, and a Saved one fails until the hash sees the
// change and a load brings it back.
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "mow/sim/bytes.hpp"
#include "support/territory_rig.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

namespace rts {
struct WorldResourcesProbe {
    static MatchWorld& world(Simulation& simulation) { return simulation.world_; }
};
}  // namespace rts

using namespace rts;

namespace {
std::vector<uint8_t> saved(const Simulation& simulation) {
    mow::sim::ByteWriter out;
    simulation.write_full_state(out);
    return out.data();
}

// A small match with sight on, so that every part of a save has something to be about.
struct Match {
    Simulation simulation;
    EntityId unit = INVALID_ENTITY;
    Match() {
        test_access(simulation).configure_world_size(fx(4000.0f), fx(4000.0f));
        simulation.start();
        test_access(simulation).enable_ai(false);
        const EntityId west = test_access(simulation).create_faction_base(FactionId::ELITE_PRECISION, fx(-1000.0f), fx(0.0f));
        const EntityId east = test_access(simulation).create_faction_base(FactionId::MASS_WARFARE, fx(1000.0f), fx(0.0f));
        unit = static_cast<EntityId>(test_access(simulation).create_unit_with_type(
            fx(-900.0f), fx(0.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
        test_access(simulation).begin_match(west, east);
        for (int tick = 0; tick < 3; ++tick) simulation.step();
    }
    MatchWorld& world() { return WorldResourcesProbe::world(simulation); }
};

// One change to each resource that a match could hold.
std::map<std::string, std::function<void(Match&)>> changes() {
    return {
        {"run", [](Match& m) { ++m.world().run.tick; }},
        {"theater", [](Match& m) { m.world().theater.water_rules = !m.world().theater.water_rules; }},
        {"entities", [](Match& m) { m.world().entities.create_entity(); }},
        {"components", [](Match& m) { m.world().components.get_component<Health>(m.unit)->current -= Amount::one(); }},
        {"roster", [](Match& m) { ++m.world().roster.counts[0]; }},
        {"command_log", [](Match& m) { m.world().command_log.push_back(InputCommand{}); }},
        {"commands", [](Match& m) { m.world().commands.inject_local_command(InputCommand{}); }},
        {"match", [](Match& m) { m.world().match.victory_reason = 1; }},
        {"sites", [](Match& m) { m.world().sites.captures.push_back({m.unit, 2, 3}); }},
        {"fuel", [](Match& m) { ++m.world().fuel.starved[0]; }},
        {"power_work", [](Match& m) { m.world().power_work.tasks.push_back(PowerTask{}); }},
        {"transport", [](Match& m) { ++m.world().transport.next_order_id; }},
        {"layout", [](Match& m) { ++m.world().layout.roads_built; }},
        {"summary", [](Match& m) { m.world().summary.built = !m.world().summary.built; }},
        {"delivery_rule", [](Match& m) { m.world().delivery_rule.radius += Fixed::one(); }},
        {"production", [](Match& m) { ++m.world().production.extraction_count; }},
        {"damaged_entities", [](Match& m) { m.world().damaged_entities.push_back(m.unit); }},
        {"projectiles", [](Match& m) { ++m.world().projectiles.total_spawned; }},
        {"ai", [](Match& m) { ++m.world().ai.waves_launched; }},
        {"build_log", [](Match& m) { m.world().build_log.placed.push_back({m.unit, 100, Position{}}); }},
        {"terrain", [](Match& m) { m.world().terrain.set_world_bounds(fx(4100.0f), fx(4100.0f)); }},
        {"roads", [](Match& m) { m.world().roads.add_completed(fx(0.0f), fx(0.0f), fx(300.0f), fx(0.0f), fx(8.0f)); }},
        {"power_grid", [](Match& m) {
             m.world().power_grid.add_node({7, PowerNodeKind::STATION, fx(0.0f), fx(0.0f), -1, Amount::one(), Amount::zero()});
         }},
        {"ports", [](Match& m) {
             Port port;
             port.id = 1;
             m.world().ports.add(port);
         }},
        {"territory", [](Match& m) {
             TerritoryRig(m.world().territory).add_installation(fx(0.0f), fx(0.0f), InstallationType::AIRFIELD, FactionId::ELITE_PRECISION);
         }},
        {"control_points", [](Match& m) {
             m.world().control_points.begin({ControlPointDefinition{fx(0.0f), fx(0.0f), fx(20.0f)}},
                                            FactionId::ELITE_PRECISION, FactionId::MASS_WARFARE, 100u);
         }},
        {"reinforcement_delivery", [](Match& m) {
             m.world().reinforcement_delivery.configure(fx(0.0f), fx(0.0f), fx(50.0f), FactionId::ELITE_PRECISION);
         }},
        {"requisitions", [](Match& m) { ++m.world().requisitions.next_order_id; }},
        {"logistics", [](Match& m) { ++m.world().logistics.crashed_aircraft_count; }},
        {"grids", [](Match& m) { m.world().grids.ground.set_cell(1, 1, false); }},
        {"spatial", [](Match& m) { m.world().spatial.insert(m.unit, fx(1234.0f), fx(0.0f)); }},
        {"sight", [](Match& m) { ++m.world().sight.revision; }},
        {"contacts", [](Match& m) { m.world().contacts.cells[5] ^= 1u; }},
        {"observers", [](Match& m) { m.world().observers.by_side[0].push_back(m.unit); }},
        {"events", [](Match& m) { ++m.world().events.combat_sequence; }},
        {"playback", [](Match& m) { m.world().playback.orders.push_back(InputCommand{}); }},
        {"match_record", [](Match& m) { m.world().match_record.add_hash(1, 2); }},
    };
}
}  // namespace

TEST(every_world_resource_is_saved_and_hashed_or_says_why_not) {
    const auto known = changes();
    std::size_t listed = 0;
    for (const WorldResourceInfo& resource : kWorldResources) {
        ++listed;
        const std::string name = resource.name;
        const auto change = known.find(name);
        if (change == known.end()) {
            throw std::runtime_error("no way here to change the resource " + name +
                                     ": add one, and see that write_full_state writes it");
        }
        Match match;
        const std::vector<uint8_t> before = saved(match.simulation);
        const uint64_t hash_before = match.simulation.full_state_hash();
        change->second(match);
        const std::vector<uint8_t> after = saved(match.simulation);
        const uint64_t hash_after = match.simulation.full_state_hash();
        if (resource.kind != ResourceKind::Saved) {
            if (after != before || hash_after != hash_before)
                throw std::runtime_error("the resource " + name + " is listed as not saved, but a save holds it");
            continue;
        }
        if (after == before || hash_after == hash_before)
            throw std::runtime_error("a change to the resource " + name + " is not in the save and the hash");
        Simulation loaded;
        if (!loaded.read_full_state(after, hash_after))
            throw std::runtime_error("the resource " + name + " does not load: " + loaded.load_error());
        if (saved(loaded) != after)
            throw std::runtime_error("a load does not bring back the resource " + name);
    }
    if (known.size() != listed) throw std::runtime_error("a change is listed here for something that is no resource");
}

TEST(an_unchanged_match_world_is_what_a_save_of_it_brings_back) {
    // The unchanged match round-trips, so a failure above is the change's.
    Match match;
    Simulation loaded;
    if (!loaded.read_full_state(saved(match.simulation), match.simulation.full_state_hash()))
        throw std::runtime_error(loaded.load_error());
}
