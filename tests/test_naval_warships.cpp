// Warships (issue #26): every faction has a submarine, a destroyer, a cruiser and a
// battleship. Their unit data, and the submarine's one rule: it runs submerged, and a side
// sees it only while one of its own ships or ground units is within the boat's
// submerged_detection_range. Aircraft and radar never find it. Everything reads
// data/unit_faction_stats.json and runs the real sight, radar and combat code in a match.
#include "test_framework.hpp"
#include "simulation/simulation.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/weapon.hpp"

#include <algorithm>
#include <array>
#include <string>
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

const std::array<std::pair<const char*, FactionId>, 3> kFactions = {{
    {"ELITE", FactionId::ELITE_PRECISION},
    {"MASS", FactionId::MASS_WARFARE},
    {"INDUSTRIAL", FactionId::INDUSTRIAL_EXPERIMENTAL},
}};
const std::array<const char*, 4> kClasses = {"SUBMARINE", "DESTROYER", "CRUISER", "BATTLESHIP"};

UnitType type_of(const std::string& key) {
    const auto type = unit_type_from_key(key);
    require(type.has_value(), "unit data has " + key);
    return *type;
}
const UnitPrototype& unit(const std::string& key) { return get_unit_prototypes().at(type_of(key)); }

constexpr float kX = -12500.0f, kY = 0.0f;

// A match on flat open ground, sight on and the AI off.
struct Sea {
    Simulation simulation;
    Sea() {
        auto access = test_access(simulation);
        access.configure_world_size(fx(40000.0f), fx(40000.0f));
        access.terrain().load_from_file("godot/project/scenarios/terrain.json");
        access.terrain().set_world_bounds(fx(40000.0f), fx(40000.0f));
        simulation.start();
        access.enable_ai(false);
        access.terrain().flatten_rect(fx(kX), fx(kY), fx(3000.0f), fx(3000.0f), fx(100.0f));
        const EntityId player = access.create_faction_base(FactionId::ELITE_PRECISION, fx(kX - 2500.0f), fx(kY - 2500.0f));
        const EntityId enemy = access.create_faction_base(FactionId::MASS_WARFARE, fx(kX + 2500.0f), fx(kY + 2500.0f));
        access.begin_match(player, enemy);
    }
    ~Sea() { simulation.stop(); }
    EntityId spawn(const std::string& key, FactionId faction, float x, float y) {
        const int id = test_access(simulation).create_unit_with_type(fx(kX + x), fx(kY + y), type_of(key), faction);
        require(id >= 0, key + " spawns");
        return static_cast<EntityId>(id);
    }
    void place(EntityId unit, float x, float y) {
        auto* position = test_access(simulation).component_manager().get_component<Position>(unit);
        position->x = fx(kX + x);
        position->y = fx(kY + y);
        test_access(simulation).spatial_grid().update(unit, position->x, position->y);
    }
    void run(int ticks) { for (int tick = 0; tick < ticks; ++tick) simulation.step(); }
    float health(EntityId unit) {
        Amount current, maximum;
        simulation.get_unit_health(unit, current, maximum);
        return fl(current);
    }
};
}  // namespace

TEST(every_faction_has_a_submarine_destroyer_cruiser_and_battleship) {
    for (const auto& [prefix, faction] : kFactions) {
        for (const char* cls : kClasses) {
            const std::string key = std::string(prefix) + "_" + cls;
            const auto& ship = unit(key);
            require(ship.faction == faction, key + " belongs to its own faction");
            require(ship.is_naval && !ship.is_aircraft && !ship.cargo_transport, key + " is a warship");
            require(fl(ship.weapon.damage) > 0.0f && ship.weapon.hits_ground, key + " is armed against ships and the shore");
            require(!ship.visual_id.empty(), key + " has a visual");
        }
        const std::string p(prefix);
        const auto &sub = unit(p + "_SUBMARINE"), &destroyer = unit(p + "_DESTROYER"),
                   &cruiser = unit(p + "_CRUISER"), &battleship = unit(p + "_BATTLESHIP");
        require(battleship.weapon.range > cruiser.weapon.range && cruiser.weapon.range > destroyer.weapon.range,
                p + ": the battleship outranges the cruiser, which outranges the destroyer");
        require(battleship.hp > cruiser.hp && cruiser.hp > destroyer.hp && destroyer.hp > sub.hp,
                p + ": the bigger the hull, the more it takes");
        require(battleship.material_cost > cruiser.material_cost && cruiser.material_cost > destroyer.material_cost,
                p + ": the bigger the hull, the more it costs");
        require(destroyer.weapon.hits_air && cruiser.weapon.hits_air, p + ": destroyers and cruisers screen against aircraft");
        require(!sub.weapon.hits_air && !battleship.weapon.hits_air, p + ": submarines and battleships cannot fire at aircraft");
        require(destroyer.speed > cruiser.speed && cruiser.speed > battleship.speed, p + ": the destroyer is fastest");
        // Whatever the boat fires on is close enough to find it.
        require(sub.submerged_detection_range >= sub.weapon.range, p + ": a submarine can be found by what it attacks");
        for (const char* cls : {"DESTROYER", "CRUISER", "BATTLESHIP"})
            require(unit(p + "_" + cls).submerged_detection_range == Fixed::zero(), p + "_" + cls + " sails on the surface");
    }
}

TEST(a_submerged_submarine_is_seen_only_by_a_ship_or_ground_unit_inside_its_detection_range) {
    Sea sea;
    auto& sim = sea.simulation;
    const auto& boat = unit("MASS_SUBMARINE");
    const float detection = fl(boat.submerged_detection_range);
    const EntityId sub = sea.spawn("MASS_SUBMARINE", FactionId::MASS_WARFARE, 0.0f, 0.0f);
    const EntityId surface = sea.spawn("MASS_DESTROYER", FactionId::MASS_WARFARE, 0.0f, 40.0f);
    // An Elite destroyer whose eyes reach the spot, but which is out of the boat's detection range.
    const EntityId destroyer = sea.spawn("ELITE_DESTROYER", FactionId::ELITE_PRECISION, detection + 40.0f, 0.0f);
    require(fl(unit("ELITE_DESTROYER").view_range) > detection + 40.0f, "the destroyer looks farther than the boat can be heard");
    sea.run(10);
    require(sim.can_see(FactionId::ELITE_PRECISION, fx(kX), fx(kY)), "the Elite side watches the boat's spot");
    require(sim.is_visible_to(FactionId::ELITE_PRECISION, surface), "a surface ship there is seen");
    require(!sim.is_visible_to(FactionId::ELITE_PRECISION, sub), "the submerged boat is not");
    const auto seen = sim.seen_enemies(FactionId::ELITE_PRECISION);
    require(std::find(seen.begin(), seen.end(), sub) == seen.end(), "nor is it among the enemies the side (and its AI) sees");
    require(sim.find_nearest_visible_enemy(FactionId::ELITE_PRECISION, fx(kX), fx(kY), fx(10.0f)) == 0,
            "nor is it found as the nearest enemy");

    sea.place(destroyer, detection - 10.0f, 0.0f);
    sea.run(10);
    require(sim.is_visible_to(FactionId::ELITE_PRECISION, sub), "a destroyer inside the detection range finds it");
    sea.place(destroyer, detection + 40.0f, 0.0f);
    sea.run(10);
    require(!sim.is_visible_to(FactionId::ELITE_PRECISION, sub), "and it is lost again when the destroyer pulls away");

    // An aircraft over the boat does not find it, however close.
    const EntityId fighter = sea.spawn("ELITE_T1_FIGHTER", FactionId::ELITE_PRECISION, 5.0f, 5.0f);
    test_access(sim).component_manager().get_component<Aircraft>(fighter)->status = Aircraft::Status::AIRBORNE;
    sea.run(10);
    require(!sim.is_visible_to(FactionId::ELITE_PRECISION, sub), "an aircraft overhead does not find a submerged boat");
}

TEST(radar_gives_no_contact_for_a_submerged_submarine) {
    Sea sea;
    auto& sim = sea.simulation;
    sea.spawn("MASS_SUBMARINE", FactionId::MASS_WARFARE, 0.0f, 0.0f);
    const EntityId observer = sea.spawn("ELITE_DESTROYER", FactionId::ELITE_PRECISION, 400.0f, 0.0f);
    require(fl(unit("ELITE_DESTROYER").intel_range) > 400.0f, "the boat is inside the destroyer's radar");
    (void)observer;
    sea.run(10);
    require(sim.radar_contacts(FactionId::ELITE_PRECISION).empty(), "radar finds no submerged boat");
    sea.spawn("MASS_DESTROYER", FactionId::MASS_WARFARE, 0.0f, 0.0f);
    sea.run(10);
    require(sim.radar_contacts(FactionId::ELITE_PRECISION).size() == 1, "a surface ship in the same place is a contact");
}

TEST(a_hidden_submarine_is_not_fired_on_and_is_answered_once_it_attacks) {
    Sea sea;
    const float detection = fl(unit("MASS_SUBMARINE").submerged_detection_range);
    const float sub_range = fl(unit("MASS_SUBMARINE").weapon.range);
    const EntityId sub = sea.spawn("MASS_SUBMARINE", FactionId::MASS_WARFARE, 0.0f, 0.0f);
    // Inside the Elite destroyer's gun range and sight, but outside the boat's detection range.
    const EntityId destroyer = sea.spawn("ELITE_DESTROYER", FactionId::ELITE_PRECISION, detection + 10.0f, 0.0f);
    require(fl(unit("ELITE_DESTROYER").weapon.range) > detection + 10.0f, "the boat is inside the destroyer's gun range");
    const float sub_full = sea.health(sub);
    sea.run(200);   // ten seconds
    require(sea.health(sub) == sub_full, "nothing fires on a boat the side cannot find");

    // The boat closes to torpedo range; its target is then close enough to hear it, and answers.
    sea.place(destroyer, sub_range - 10.0f, 0.0f);
    const float destroyer_full = sea.health(destroyer);
    sea.run(400);   // twenty seconds
    require(sea.health(destroyer) < destroyer_full, "the boat torpedoes the destroyer");
    require(sea.health(sub) < sub_full, "and the destroyer, now in range to find it, fires back");
}

TEST(the_submarine_rule_is_the_same_on_every_run) {
    const auto run = [] {
        Sea sea;
        const EntityId sub = sea.spawn("ELITE_SUBMARINE", FactionId::ELITE_PRECISION, 0.0f, 0.0f);
        const EntityId hunter = sea.spawn("MASS_DESTROYER", FactionId::MASS_WARFARE, 170.0f, 0.0f);
        std::string trace;
        for (int step = 0; step < 30; ++step) {
            sea.place(hunter, 170.0f - 2.0f * static_cast<float>(step), 0.0f);
            sea.run(10);
            trace += sea.simulation.is_visible_to(FactionId::MASS_WARFARE, sub) ? '1' : '0';
        }
        return trace;
    };
    const std::string first = run();
    require(first == run(), "two runs find the boat on the same steps");
    require(first.front() == '0' && first.back() == '1', "the hunter finds the boat only once it is close: " + first);
    Sea sea;
    sea.spawn("ELITE_SUBMARINE", FactionId::ELITE_PRECISION, 0.0f, 0.0f);
    sea.spawn("MASS_DESTROYER", FactionId::MASS_WARFARE, 170.0f, 0.0f);
    sea.run(10);
    require(sea.simulation.can_see(FactionId::MASS_WARFARE, fx(kX), fx(kY)), "from the start, the hunter's sight covers the boat's spot");
}
