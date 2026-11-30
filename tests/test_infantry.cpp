#include <cmath>
#include "test_framework.hpp"
#include "content/definitions.hpp"
#include "simulation/simulation.hpp"
#include "ecs/components/factions.hpp"
#include "ecs/components/faction.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

std::vector<const UnitPrototype*> infantry_units() {
    std::vector<const UnitPrototype*> result;
    for (const auto& [type, prototype] : get_unit_prototypes())
        if (prototype.soldiers > 0) result.push_back(&prototype);
    return result;
}

const UnitPrototype& infantry(FactionId faction, const std::string& echelon) {
    for (const auto* prototype : infantry_units())
        if (prototype->faction == faction && prototype->echelon == echelon) return *prototype;
    throw std::runtime_error("no " + echelon + " in the catalog for that faction");
}

// Damage a cargo ship takes from an elite company in 5 seconds, when the company
// has had `lost_fraction` of its hit points shot away first. The two runs
// create units in the same order, so their entity ids (and so their first-shot
// delays) match.
float damage_dealt_by_company(float lost_fraction) {
    Simulation simulation;
    simulation.start();
    const auto& company = infantry(FactionId::ELITE_PRECISION, "company");
    const auto shooter = static_cast<EntityId>(test_access(simulation).create_unit_with_type(fx(0.0f), fx(0.0f), company.type, FactionId::ELITE_PRECISION));
    const auto target = static_cast<EntityId>(test_access(simulation).create_unit_with_type(fx(60.0f), fx(0.0f), static_cast<UnitType>(22) /* Dockhorse Freighter, unarmed */, FactionId::MASS_WARFARE));
    test_access(simulation).stop_unit(shooter);
    test_access(simulation).stop_unit(target);
    if (lost_fraction > 0.0f) test_access(simulation).apply_damage(shooter, fx_amount(fl(company.hp) * lost_fraction));
    Amount before, max, after;
    simulation.get_unit_health(target, before, max);
    for (int tick = 0; tick < 100; ++tick) simulation.step();
    simulation.get_unit_health(target, after, max);
    simulation.stop();
    return fl(before) - fl(after);
}
}

TEST(infantry_formations_exist_for_every_faction_at_three_echelons) {
    require(infantry_units().size() == 9, "three factions have a company, a brigade and a division each");
    for (const auto faction : {FactionId::ELITE_PRECISION, FactionId::MASS_WARFARE, FactionId::INDUSTRIAL_EXPERIMENTAL}) {
        const auto& company = infantry(faction, "company");
        const auto& brigade = infantry(faction, "brigade");
        const auto& division = infantry(faction, "division");
        require(company.soldiers < brigade.soldiers && brigade.soldiers < division.soldiers, "echelons grow in soldiers");
        require(company.hp < brigade.hp && brigade.hp < division.hp, "bigger formations have more strength");
        require(company.material_cost < brigade.material_cost && brigade.material_cost < division.material_cost, "bigger formations cost more");
        require(company.footprint_radius < brigade.footprint_radius && brigade.footprint_radius < division.footprint_radius,
            "bigger formations take more room");
        require(company.soldiers >= 100 && division.soldiers >= 10000, "a company is about a hundred soldiers and a division about ten thousand");
    }
}

TEST(infantry_figures_never_outnumber_soldiers_and_each_stands_for_several) {
    for (const auto* unit : infantry_units()) {
        require(unit->figures >= 1 && unit->figures <= unit->soldiers, unit->key + " draws 1 to soldiers figures");
        require(unit->figures < unit->soldiers, unit->key + " is a formation, not one figure per soldier");
        require(unit->strategic_icon == "infantry" && unit->nato_symbol == "infantry", unit->key + " is drawn as infantry on the map");
        require(!unit->is_aircraft && !unit->is_naval && unit->fuel_per_km == Amount::zero(), unit->key + " walks and burns no fuel");
    }
}

TEST(only_companies_can_be_dropped_by_parachute) {
    for (const auto* unit : infantry_units())
        require(unit->airdrop == (unit->echelon == "company"), unit->key + " airdrop flag matches its echelon");
}

TEST(vehicles_have_no_soldiers) {
    require(get_unit_prototypes().at(UnitType::ELITE_MAIN_BATTLE_TANK).soldiers == 0, "a tank is not a formation");
    require(formation_strength_fraction(0, Amount::from_int(10), Amount::from_int(500)) == Amount::one(), "a vehicle always fires at full strength");
}

TEST(strength_fraction_follows_hit_points_and_stays_in_range) {
    require(formation_strength_fraction(120, Amount::from_int(300), Amount::from_int(300)) == Amount::one(), "unhurt is full strength");
    require(formation_strength_fraction(120, Amount::from_int(75), Amount::from_int(300)) == Amount::from_ratio(1, 4), "a quarter of the hit points is a quarter strength");
    require(formation_strength_fraction(120, Amount::from_int(-5), Amount::from_int(300)) == Amount::zero(), "never below zero");
    require(formation_strength_fraction(120, Amount::from_int(400), Amount::from_int(300)) == Amount::one(), "never above one");
}

TEST(a_formation_that_has_lost_soldiers_fires_less_damage) {
    const float full = damage_dealt_by_company(0.0f);
    const float mauled = damage_dealt_by_company(0.75f);
    require(full > 20.0f, "a full-strength company hurts a target in range (dealt " + std::to_string(full) + ")");
    require(mauled > 0.0f, "a company at a quarter strength still fires");
    const float ratio = mauled / full;
    require(ratio > 0.18f && ratio < 0.32f,
        "at a quarter of its strength it does about a quarter of the damage (ratio " + std::to_string(ratio) + ")");
}

TEST(a_new_infantry_entry_is_validated) {
    const std::string tail = ",\"weapon\":{\"damage\":3,\"range\":40,\"fire_rate\":2,\"projectile_speed\":9,\"aoe_radius\":1,\"lead_bias\":0.5}}";
    const std::string base = "{\"id\":200,\"type\":\"TEST_INF\",\"name\":\"T\",\"faction\":\"MASS_WARFARE\",\"visual_id\":\"v\","
        "\"material_cost\":10,\"build_time_seconds\":1,\"hp\":10,\"speed\":1,\"range\":10,\"view_range\":10,"
        "\"nato_symbol\":\"infantry\",\"strategic_icon\":\"infantry\","
        "\"steering\":{\"acceleration\":1,\"deceleration\":1,\"turn_rate\":1,\"turn_rate_at_speed\":1,\"minimum_turn_radius\":1,"
        "\"max_reverse_speed\":1,\"reverse_preference_threshold\":1,\"steering_response\":1,\"maneuver_turn_rate\":1,\"can_pivot_turn\":false}";
    const auto parses = [&](const std::string& extra) {
        try { parse_unit_catalog("{\"unit_types\":[" + base + extra + tail + "]}"); return true; }
        catch (const std::exception&) { return false; }
    };
    require(parses(",\"soldiers\":100,\"echelon\":\"company\",\"figures\":10"), "a complete formation parses");
    require(!parses(",\"soldiers\":100,\"figures\":10"), "soldiers without an echelon is rejected");
    require(!parses(",\"soldiers\":100,\"echelon\":\"company\""), "soldiers without figures is rejected");
    require(!parses(",\"soldiers\":100,\"echelon\":\"company\",\"figures\":101"), "more figures than soldiers is rejected");
    require(!parses(",\"soldiers\":0,\"echelon\":\"company\",\"figures\":1"), "zero soldiers is rejected");
    require(!parses(",\"soldiers\":10.5,\"echelon\":\"company\",\"figures\":2"), "a fractional soldier count is rejected");
}
