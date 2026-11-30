// Two human sides each keep their own intelligence records: the same state on every peer, whichever
// side its player is, and neither side's records are made by, or shown to, the other.
#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

#include "content/file_host_io.hpp"
#include "content/scenario_loader.hpp"
#include "ecs/components/faction.hpp"
#include "simulation/save_game.hpp"
#include "simulation/simulation.hpp"
#include "simulation/world_setup.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {

void check(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error(reason);
}

constexpr FactionId kFirst = FactionId::ELITE_PRECISION;
constexpr FactionId kSecond = FactionId::MASS_WARFARE;

// The shipped world, with a tank of each side close enough to see one another.
struct Meeting {
    Simulation simulation;
    EntityId tank[2]{};
    explicit Meeting(uint8_t observers) {
        content::install_file_host_io();
        ScenarioDefinition definition;
        check(content::load_scenario("data/scenarios/broken_strait/scenario.json", definition).empty(), "scenario loads");
        definition.layout.present = false;
        check(simulation.build_world(definition).empty(), "world builds");
        test_access(simulation).enable_ai(false);
        const EntityId engineer = simulation.world_summary().engineer[0];
        const Fixed x = simulation.get_unit_x(engineer), y = simulation.get_unit_y(engineer);
        tank[0] = static_cast<EntityId>(test_access(simulation).create_unit_with_type(x + Fixed::from_int(30), y, UnitType::ELITE_MAIN_BATTLE_TANK, kFirst));
        tank[1] = static_cast<EntityId>(test_access(simulation).create_unit_with_type(x + Fixed::from_int(90), y, UnitType::MASS_SWARM_TANK, kSecond));
        check(WorldSetup(simulation).track_players_intelligence(observers), "tracking set before the first tick");
    }
    void run(int ticks) {
        for (int i = 0; i < ticks; ++i) simulation.step();
    }
    bool holds(FactionId viewer, EntityId entity) const {
        const auto records = simulation.intelligence_records(viewer);
        return std::any_of(records.begin(), records.end(), [entity](const Intelligence& r) { return r.entity_id == entity; });
    }
    // False for a record of the viewer's own unit. (A record may outlive its unit: a unit
    // destroyed out of sight is still remembered, and has no side to ask any more.)
    bool is_own(FactionId viewer, EntityId entity) {
        const auto* faction = test_access(simulation).component_manager().get_component<Faction>(entity);
        return faction && faction->faction_id == viewer;
    }
};

}  // namespace

TEST(two_observing_sides_each_keep_only_their_own_intelligence) {
    Meeting match(0b011);
    match.run(40);
    check(match.simulation.intelligence_observers() == 0b011, "both sides observe");
    check(match.holds(kFirst, match.tank[1]), "side 0 has a record of the tank it sees");
    check(match.holds(kSecond, match.tank[0]), "side 1 has a record of the tank it sees");
    check(!match.holds(kFirst, match.tank[0]) && !match.holds(kSecond, match.tank[1]), "nobody records its own units");
    for (const FactionId viewer : {kFirst, kSecond}) {
        for (const Intelligence& record : match.simulation.intelligence_records(viewer)) {
            check(record.observer == viewer, "a side is given only records it made");
            check(!match.is_own(viewer, record.entity_id), "and none is of its own units");
        }
    }
    // The other side's record cannot be asked about either.
    check(match.simulation.intelligence_age_ticks(kFirst, match.tank[1]) >= 0, "own record has an age");
    check(match.simulation.intelligence_age_ticks(kSecond, match.tank[1]) == -1 &&
          !match.simulation.is_intelligence_stale(kSecond, match.tank[1]), "the other side's record answers nothing");
}

TEST(a_one_sided_match_records_what_it_always_did_and_two_observers_add_the_others_view) {
    Meeting one(0b001), both(0b011);
    one.run(40);
    both.run(40);
    const auto alone = one.simulation.intelligence_records(kFirst);
    const auto shared = both.simulation.intelligence_records(kFirst);
    check(!alone.empty() && alone.size() == shared.size(), "side 0 holds the same records");
    for (size_t i = 0; i < alone.size(); ++i) {
        check(alone[i].entity_id == shared[i].entity_id && alone[i].last_x == shared[i].last_x &&
              alone[i].last_y == shared[i].last_y && alone[i].last_seen_tick == shared[i].last_seen_tick, "record for record");
    }
    check(one.simulation.intelligence_records(kSecond).empty(), "with one observer the other side holds nothing");
}

TEST(two_peers_with_both_sides_observing_hash_alike_and_a_save_keeps_both_views) {
    // What a peer is given does not depend on which side its player is, so the two are alike.
    Meeting host(0b011), guest(0b011);
    check(host.simulation.full_state_hash() == guest.simulation.full_state_hash(), "same state before the first tick");
    host.run(60);
    guest.run(60);
    check(host.simulation.full_state_hash() == guest.simulation.full_state_hash(), "and after 60 ticks");
    // A host that set the observer to its own player would not agree: the handshake refuses it.
    Meeting own_side_only(0b010);
    check(own_side_only.simulation.full_state_hash() != Meeting(0b011).simulation.full_state_hash(), "the setting is state");

    // Take one tank away so that a record is a memory, not a live contact.
    test_access(host.simulation).destroy_unit(host.tank[0]);
    host.run(1);
    const std::vector<uint8_t> save = save_to_bytes(host.simulation);
    Simulation loaded;
    check(load_from_bytes(loaded, save).empty(), "the save loads");
    check(loaded.full_state_hash() == host.simulation.full_state_hash(), "the same state");
    check(loaded.intelligence_observers() == 0b011, "both observers");
    for (const FactionId viewer : {kFirst, kSecond}) {
        check(loaded.intelligence_records(viewer).size() == host.simulation.intelligence_records(viewer).size(),
              "each side's records came back as its own");
    }
}

TEST(intelligence_for_three_sides_or_none_is_refused) {
    Meeting match(0b001);
    check(!test_access(match.simulation).track_players_intelligence(0), "no side");
    check(!test_access(match.simulation).track_players_intelligence(0b111), "three sides would need two records for one unit");
    check(!test_access(match.simulation).track_players_intelligence(0b1000), "no such side");
    check(match.simulation.intelligence_observers() == 0b001, "and nothing changed");
}
