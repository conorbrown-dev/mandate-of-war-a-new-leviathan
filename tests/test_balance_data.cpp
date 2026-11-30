// data/balance.json: what the reader takes and what it refuses (S25b).
#include <string>

#include "content/definitions.hpp"
#include "data/balance_rules.hpp"
#include "test_framework.hpp"

using namespace rts;

namespace {

void check(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error(what);
}

std::string shipped_balance() { return read_game_data("balance.json"); }

// The shipped file with one piece of text, which must be in it, replaced.
std::string edited(const std::string& from, const std::string& to) {
    std::string text = shipped_balance();
    const auto at = text.find(from);
    check(at != std::string::npos, "the shipped file has " + from);
    text.replace(at, from.size(), to);
    return text;
}

std::string refusal(const std::string& json) {
    try {
        parse_balance_rules(json);
    } catch (const std::runtime_error& error) {
        return error.what();
    }
    return {};
}

void refused(const std::string& from, const std::string& to, const std::string& message) {
    const std::string got = refusal(edited(from, to));
    check(got == message, "changing " + from + " to " + to + " should be refused with \"" + message + "\", got \"" + got + "\"");
}

}  // namespace

TEST(the_shipped_balance_figures_are_whole_and_inside_their_limits) {
    const BalanceRules rules = parse_balance_rules(shipped_balance());
    check(balance_rules_fault(rules).empty(), "no fault");
    check(balance_rules_fault(balance_rules()).empty(), "and the rules hold the same sort of set");
    check(rules.ports.hold_ticks == 160 && rules.forward_base.build_ticks == 200 && rules.sight.refresh_ticks == 5,
          "times in seconds are held as whole ticks");
}

TEST(a_balance_figure_that_is_missing_never_acts_as_zero) {
    // A source that fills nothing in, or forgets one figure.
    check(!balance_rules_fault(BalanceRules{}).empty(), "an empty set is refused");
    const BalanceRules shipped = parse_balance_rules(shipped_balance());
    BalanceRules forgot = shipped;
    forgot.fuel.shipment_material_cost = kUnsetAmount;
    check(balance_rules_fault(forgot) == "balance figure fuel.shipment_material_cost is missing or out of range", "a price");
    forgot = shipped;
    forgot.transport.departure_spacing_seconds = kUnsetCount;
    check(balance_rules_fault(forgot) == "balance figure transport.departure_spacing_seconds is missing or out of range",
          "a count that may be zero");
    forgot = shipped;
    forgot.ai.paradrop_spacing_ticks = kUnsetTicks;
    check(!balance_rules_fault(forgot).empty(), "a time that may be zero");
    forgot = shipped;
    forgot.structures.airfield.site.direct_slope = kUnsetAmount;
    check(!balance_rules_fault(forgot).empty(), "a figure deep inside a group");
}

TEST(a_broken_balance_file_is_refused_with_the_figure_named) {
    check(refusal("[]") == "balance.json: not a JSON object", "not an object");
    refused("\"version\": 1", "\"version\": 2", "balance.json: version must be 1");
    refused("\"hold_seconds\": 8,", "", "balance.json: ports.hold_seconds is missing");
    refused("\"hold_seconds\": 8,", "\"hold_seconds\": \"8\",", "balance.json: ports.hold_seconds must be a number");
    refused("\"hold_seconds\": 8,", "\"hold_seconds\": 8.02,",
            "balance.json: ports.hold_seconds must be a whole number of ticks (a multiple of 0.05 seconds)");
    refused("\"hold_seconds\": 8,", "\"hold_seconds\": -8,", "balance.json: ports.hold_seconds is out of range");
    refused("\"hold_seconds\": 8,", "\"hold_seconds\": 0,",
            "balance.json: balance figure ports.hold_seconds is missing or out of range");
    refused("\"ship_capacity\": 4,", "\"ship_capacity\": 4.5,", "balance.json: transport.ship_capacity must be a whole number");
    refused("\"ship_capacity\": 4,", "\"ship_capacity\": 0,",
            "balance.json: balance figure transport.ship_capacity is missing or out of range");
    refused("\"shipment_load\": 2000,", "\"shipment_load\": -1,",
            "balance.json: balance figure fuel.shipment_load is missing or out of range");
    refused("\"work_radius_m\": 40,", "\"work_radius_m\": 1e39,", "balance.json: power.work_radius_m is out of range");
    refused("\"steering_can_pivot_turn\": false", "\"steering_can_pivot_turn\": 0",
            "balance.json: unit_defaults.steering_can_pivot_turn must be true or false");
    refused("\"unit_cap_per_player\": 2000,", "\"unit_cap_per_player\": 2001,",
            "balance.json: balance figure economy.unit_cap_per_player is missing or out of range");
    refused("\"service_health\": 600,", "\"service_health\": 3001,",
            "balance.json: balance figure ports.service_health is missing or out of range");
    refused("\"low_fuel\": 1500,", "\"low_fuel\": 1500, \"low_fule\": 2,", "balance.json: unknown figure ai.low_fule");
    refused("\"ai\": {", "\"spare\": {}, \"ai\": {", "balance.json: unknown figure spare");
    refused("\"ports\": {", "\"harbours\": {", "balance.json: ports is missing");
    check(refusal(edited("\"ports\": {", "\"ports\": {\"notes\": \"words may stand anywhere\",")).empty(), "notes");
}

TEST(the_figures_that_left_the_code_hold_the_values_the_code_had) {
    const BalanceRules rules = parse_balance_rules(shipped_balance());
    check(rules.air.airbase_recovery_radius == Fixed::from_int(500) &&
              rules.air.carrier_recovery_radius == Fixed::from_int(300),
          "recovery radii");
    check(rules.transport.fallback_cargo_aircraft_speed == 90 && rules.transport.fallback_cargo_ship_speed == 7,
          "fallback speeds");
    const UntypedUnitRules& unit = rules.untyped_unit;
    check(unit.health == Amount::from_int(100) && unit.weapon_damage == Amount::from_int(10) &&
              unit.weapon_range == Fixed::from_int(100) && unit.weapon_reload_ticks == 20 &&
              unit.weapon_projectile_speed == Fixed::from_int(200) && unit.weapon_lead_bias == Fixed::from_ratio(1, 2) &&
              unit.weapon_blast_radius == Fixed::zero(),
          "the unit with no type");
    const InstallationBonusRules& bonus = rules.installations;
    check(bonus.command_post_production == Amount::from_ratio(2, 10) &&
              bonus.command_post_defense == Amount::from_ratio(3, 10) &&
              bonus.command_post_view_range_bonus == Fixed::from_int(50) &&
              bonus.forward_base_production == Amount::from_ratio(1, 10) &&
              bonus.forward_base_defense == Amount::from_ratio(2, 10) &&
              bonus.logistics_hub_production == Amount::from_ratio(15, 100) &&
              bonus.defensive_battery_defense == Amount::from_ratio(4, 10),
          "installation bonuses");
    const ZoneRateRules& rate = rules.zone_progress_rates;
    check(rate.recon == Amount::from_ratio(15, 10) && rate.seizure == Amount::from_ratio(8, 10) &&
              rate.secure == Amount::from_ratio(12, 10) && rate.consolidation == Amount::from_ratio(6, 10) &&
              rate.establishment == Amount::from_ratio(5, 10) && rate.other == Amount::one(),
          "zone rates");
    const NativeSkirmishRules& field = rules.native_skirmish;
    check(field.runway_capacity == 2 && field.refuel_rate == 20 && field.rearm_rate == 10 &&
              field.airbase_fuel == Amount::from_int(10000) && field.airbase_munitions == Amount::from_int(10000) &&
              field.naval_recovery_radius == Fixed::from_int(80),
          "the native skirmish's airfield");
    refused("\"carrier_recovery_radius_m\": 300,", "", "balance.json: air.carrier_recovery_radius_m is missing");
    refused("\"runway_capacity\": 2,", "\"runway_capacity\": 0,",
            "balance.json: balance figure native_skirmish.runway_capacity is missing or out of range");
}
