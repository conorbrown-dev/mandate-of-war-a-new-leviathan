#include <stdexcept>
#include <filesystem>
#include <string>

#include "content/match_replay.hpp"
#include "content/skirmish.hpp"
#include "mod/mod_manifest.hpp"
#include "simulation/world_setup.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

// World set-up (R1): a host builds a world before its first tick; after it, only commands change it.

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }
const char* kSkirmish = "godot/project/scenarios/two_landmass_skirmish.json";

EntityId first_aircraft(Simulation& s) {
    for (const EntityId id : s.get_entity_list()) {
        if (test_access(s).component_manager().get_component<Aircraft>(id)) return id;
    }
    return INVALID_ENTITY;
}
ReplaySetup broken_strait() {
    ReplaySetup setup;
    setup.scenario_id = "broken_strait";
    setup.map_size_km = 40;
    return setup;
}
}  // namespace

TEST(the_set_up_path_builds_a_world_before_the_first_tick) {
    Simulation s;
    WorldSetup setup(s);
    check(setup.open() && setup.new_world(), "a new world is open");
    const EntityId base = setup.create_faction_base(FactionId::ELITE_PRECISION, fx(-100.0f), fx(0.0f));
    check(base != INVALID_ENTITY, "a base");
    const int plane = setup.create_unit(fx(-100.0f), fx(0.0f), UnitType::ELITE_T1_FIGHTER, FactionId::ELITE_PRECISION);
    check(plane > 0 && setup.set_aircraft_tank(static_cast<EntityId>(plane), Amount::from_int(90)), "a plane with its tank");
    const auto* aircraft = test_access(s).component_manager().get_component<Aircraft>(static_cast<EntityId>(plane));
    check(aircraft->fuel == Amount::from_int(90) && aircraft->max_fuel == Amount::from_int(90), "which starts full");
    check(!setup.set_aircraft_tank(base, Amount::from_int(90)), "a base has no tank");
    check(setup.hold_position(static_cast<EntityId>(plane)) && setup.set_ground(0, 0, false) && setup.enable_theater_water_rules(), "the rest");
}

TEST(the_set_up_path_refuses_every_change_once_a_tick_has_run) {
    Simulation s;
    WorldSetup setup(s);
    check(setup.new_world(), "a world");
    const EntityId base = setup.create_faction_base(FactionId::ELITE_PRECISION, fx(-100.0f), fx(0.0f));
    const auto plane = static_cast<EntityId>(setup.create_unit(fx(-100.0f), fx(0.0f), UnitType::ELITE_T1_FIGHTER, FactionId::ELITE_PRECISION));
    s.step();
    for (const bool stopped : {false, true}) {
        if (stopped) s.stop();
        const uint64_t before = s.full_state_hash();
        check(!setup.open(), "closed, running or stopped");
        ScenarioDefinition definition;
        check(!setup.set_ground(0, 0, false) && !setup.enable_theater_water_rules() &&
              !setup.track_player_intelligence(FactionId::MASS_WARFARE) &&
              !setup.add_resource_node(900, ResourceNode{}) &&
              setup.create_faction_base(FactionId::MASS_WARFARE, fx(100.0f), fx(0.0f)) == INVALID_ENTITY &&
              setup.create_unit(fx(0.0f), fx(0.0f), UnitType::ELITE_PATROL_BOAT, FactionId::ELITE_PRECISION) == -1 &&
              !setup.create_blank_unit(fx(0.0f), fx(0.0f)).valid() && !setup.hold_position(plane) &&
              !setup.add_airbase(base, Airbase{}) && !setup.add_naval_base(base, fx(0.0f), fx(0.0f), fx(80.0f)) &&
              !setup.set_aircraft_tank(plane, Amount::from_int(1)) &&
              !setup.set_ai_player(FactionId::MASS_WARFARE, fx(0.0f), fx(0.0f)) && !setup.disable_ai() &&
              !setup.play_recording({}), "every change is refused");
        check(s.full_state_hash() == before && s.entity_count() == 2 && s.ai_enabled() && !s.playing_back(), "and nothing changed");
    }
}

TEST(no_other_world_replaces_a_match_that_is_under_way) {
    Simulation s;
    check(content::start_world(s, broken_strait()).empty(), "the scenario builds");
    check(content::start_world(s, broken_strait()).empty(), "and again before any tick");
    s.step();
    const uint64_t before = s.full_state_hash();
    check(content::start_world(s, broken_strait()).find("under way") != std::string::npos, "refused while under way");
    check(!WorldSetup(s).new_world(), "an empty one too");
    Skirmish skirmish(s);
    check(!skirmish.load(kSkirmish) && skirmish.error() == "A match is under way", "and the native skirmish");
    check(s.full_state_hash() == before, "nothing changed");
    s.stop();
    check(content::start_world(s, broken_strait()).empty() && s.simulation_tick() == 0, "after it ends, a new match");
}

TEST(the_native_skirmish_is_set_up_with_its_values) {
    Simulation s;
    Skirmish skirmish(s);
    check(skirmish.load(kSkirmish), "it loads");
    const EntityId plane = first_aircraft(s);
    const auto* aircraft = test_access(s).component_manager().get_component<Aircraft>(plane);
    check(aircraft && aircraft->fuel == aircraft->max_fuel && aircraft->fuel > Amount::zero() &&
          aircraft->fuel <= Amount::from_int(120), "its aircraft start with the scenario's fuel");
    check(s.tracking_player_intelligence() && s.simulation_tick() == 0, "before the first tick");
}

TEST(a_mod_unit_is_only_added_before_the_first_tick) {
    ModManager manager;
    const auto root = std::filesystem::current_path() / "test_mods";
    check(manager.load_mod_batch({root / "base_content", root / "test_mod_1"}), "the test mod loads");
    const auto id = manager.generated_units().front().content.id;
    Simulation s;
    s.start();
    check(manager.spawn_generated_unit(s, id, 0.0f, 0.0f, FactionId::MASS_WARFARE).valid(), "at set-up");
    s.step();
    const uint64_t before = s.full_state_hash();
    check(!manager.spawn_generated_unit(s, id, 1.0f, 1.0f, FactionId::MASS_WARFARE).valid() && s.full_state_hash() == before,
          "not during a match");
}
