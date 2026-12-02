// The exact numbers the rules get from the unit data: every amount to the millionth, and every
// length, speed and time as it was while the catalog held single-precision numbers. The helpers
// take either kind of number, so these pins were run against the single-precision catalog first.

#include <bit>
#include <cstdint>
#include <stdexcept>
#include <string>

#include "edge/numbers.hpp"
#include "content/definitions.hpp"
#include "content/json/json_parser.hpp"
#include "ecs/components/factions.hpp"
#include "simulation/simulation.hpp"
#include "simulation/transport_timing.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using rts::edge::ticks_covering;

using namespace rts;

namespace {

void verify(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

Amount amount_of(Amount value) { return value; }
Amount amount_of(float value) { return fx_amount(value); }
Fixed fixed_of_number(Fixed value) { return value; }
Fixed fixed_of_number(float value) { return fx(value); }
std::uint32_t single_bits(float value) { return value == 0.0f ? 0u : std::bit_cast<std::uint32_t>(value); }
std::uint32_t single_bits(legacy::Single value) { return value.bits(); }
legacy::Single single_of(float value) { return legacy::Single::from_bits(single_bits(value)).value(); }
// The single the transport sums take for a speed.
legacy::Single single_of(Fixed value) { return legacy::Single::from_fixed(value); }

// How many ticks a flight plan stays on station.
template <typename Prototype>
std::uint32_t loiter_ticks(const Prototype& prototype) {
    if constexpr (requires { prototype.recon_loiter_ticks; }) {
        return prototype.recon_loiter_ticks;
    } else {
        return ticks_covering(prototype.recon_loiter_seconds * 1000.0f);
    }
}

struct Entry {
    const data::JsonValue& object;
    std::string key;

    // The data file's figure, or `missing` when the unit does not give one.
    auto number(const char* field, decltype(1.0e6) missing = 0) const {
        const auto value = object.get(field);
        return value ? value->as_number().to_double() : missing;
    }
    // The figure as whole millionths, worked out here so that it does not lean on the loader's own
    // conversion.
    Amount millionths(const char* field) const {
        const auto scaled = number(field) * 1000000;
        return Amount::from_raw(static_cast<std::int64_t>(scaled + 0.5));
    }
    float single(const char* field, decltype(1.0e6) missing = 0) const { return static_cast<float>(number(field, missing)); }

    void amount(const char* field, Amount got) const {
        verify(got == millionths(field), key + "." + field + " is " + std::to_string(got.raw()) + " millionths");
    }
    void length(const char* field, Fixed got, decltype(1.0e6) missing = 0) const {
        verify(got == fx(single(field, missing)), key + "." + field + " is " + std::to_string(got.raw()) + "/65536");
    }
};

template <typename Each>
void for_each_unit(Each each) {
    const auto root = data::JsonParser::parse(read_game_data("unit_faction_stats.json"));
    verify(root.has_value(), "the unit data parses");
    const auto units = root->get("unit_types");
    verify(units.has_value() && units->array_size() > 30, "the unit data lists the roster");
    for (const auto& object : units->as_array()) {
        const auto type = static_cast<UnitType>(static_cast<int>(object.get("id")->as_number().toward_zero()));
        const auto& prototype = get_unit_prototypes().at(type);
        each(Entry{object, prototype.key}, type, prototype);
    }
}

} // namespace

TEST(unit_numbers_every_amount_in_the_catalog_is_the_datas_figure) {
    std::int64_t hp = 0, cost = 0, payload = 0, energy = 0, material = 0, burn = 0, ammunition_burn = 0, road = 0, damage = 0;
    size_t units = 0;
    for_each_unit([&](const Entry& entry, UnitType, const UnitPrototype& prototype) {
        ++units;
        entry.amount("hp", amount_of(prototype.hp));
        entry.amount("material_cost", amount_of(prototype.material_cost));
        entry.amount("payload", amount_of(prototype.payload));
        entry.amount("operational_energy", amount_of(prototype.operational_energy));
        entry.amount("operational_material", amount_of(prototype.operational_material));
        entry.amount("energy_consumption_rate", amount_of(prototype.energy_consumption_rate));
        entry.amount("material_consumption_rate", amount_of(prototype.material_consumption_rate));
        entry.amount("fuel_per_km", amount_of(prototype.fuel_per_km));
        hp += amount_of(prototype.hp).raw();
        cost += amount_of(prototype.material_cost).raw();
        payload += amount_of(prototype.payload).raw();
        energy += amount_of(prototype.operational_energy).raw();
        material += amount_of(prototype.operational_material).raw();
        burn += amount_of(prototype.energy_consumption_rate).raw();
        ammunition_burn += amount_of(prototype.material_consumption_rate).raw();
        road += amount_of(prototype.fuel_per_km).raw();
        damage += prototype.weapon.damage.raw();
    });
    // The totals over the shipped roster, in millionths.
    verify(units == 49, "49 units ship");
    verify(hp == 55063000000 && cost == 51175000000, "total health and price");
    verify(payload == 75000000 && energy == 1302513000000 && material == 97000000, "total stores");
    verify(burn == 28063000 && ammunition_burn == 160000 && road == 92000000, "total burn rates");
    verify(damage == 2445430000, "total damage");
}

TEST(unit_numbers_a_new_unit_carries_the_datas_figures) {
    Simulation simulation;
    simulation.start();
    test_access(simulation).enable_ai(false);
    size_t ground = 0, air = 0, sea = 0;
    for_each_unit([&](const Entry& entry, UnitType type, const UnitPrototype& prototype) {
        const int id = test_access(simulation).create_unit_with_type(fx(0), fx(0), type, prototype.faction);
        verify(id >= 0, entry.key + " spawns");
        auto& components = test_access(simulation).component_manager();
        const auto entity = static_cast<EntityId>(id);

        const auto* health = components.get_component<Health>(entity);
        verify(health != nullptr, entry.key + " has health");
        entry.amount("hp", health->current);
        entry.amount("hp", health->max);

        const auto* data = components.get_component<UnitData>(entity);
        verify(data != nullptr, entry.key + " has unit data");
        entry.length("speed", fixed_of_number(data->speed));
        entry.length("view_range", fixed_of_number(data->view_range));
        entry.length("intel_range", fixed_of_number(data->intel_range));
        const bool flies = prototype.is_aircraft;
        entry.length("flight_altitude_m", fixed_of_number(data->flight_altitude), flies ? 1500 : 0);

        entry.length("speed", fixed_of_number(prototype.speed));
        entry.length("range", fixed_of_number(prototype.range));
        entry.length("view_range", fixed_of_number(prototype.view_range));
        entry.length("intel_range", fixed_of_number(prototype.intel_range));
        entry.length("operational_range", fixed_of_number(prototype.operational_range));
        entry.length("flight_altitude_m", fixed_of_number(prototype.flight_altitude), flies ? 1500 : 0);
        entry.length("footprint_radius", fixed_of_number(prototype.footprint_radius), 4);
        verify(single_bits(prototype.build_time_seconds) == single_bits(entry.single("build_time_seconds")),
               entry.key + " keeps its build time as single precision holds it");
        verify(loiter_ticks(prototype) == ticks_covering(entry.single("recon_loiter_seconds") * 1000.0f),
               entry.key + " stays on station for the same ticks");

        if (const auto* vessel = components.get_component<NavalVessel>(entity)) {
            ++sea;
            entry.amount("operational_energy", vessel->fuel);
            entry.amount("operational_energy", vessel->max_fuel);
            entry.amount("energy_consumption_rate", vessel->fuel_consumption_rate);
        }
        if (const auto* aircraft = components.get_component<Aircraft>(entity)) {
            ++air;
            entry.amount("operational_energy", aircraft->fuel);
            entry.amount("operational_energy", aircraft->max_fuel);
            entry.amount("operational_material", aircraft->material);
            entry.amount("operational_material", aircraft->max_material);
            entry.amount("energy_consumption_rate", aircraft->fuel_consumption_rate);
            entry.amount("material_consumption_rate", aircraft->material_consumption_rate);
            entry.amount("payload", aircraft->ammunition);
            entry.amount("payload", aircraft->max_ammunition);
            entry.length("speed", aircraft->cruise_speed);
            entry.length("operational_range", aircraft->range);
            verify(aircraft->max_airborne_ticks == ticks_covering(entry.single("max_airborne_time_seconds") * 1000.0f),
                   entry.key + " may stay up for the same ticks");
        }
        // Ships and transports: the speed their voyage and flight times are summed from is the
        // data's own figure, bit for bit, whether it is read from the catalog or from the unit.
        if (prototype.is_naval || prototype.is_aircraft) {
            verify(single_of(prototype.speed).bits() == single_bits(entry.single("speed")) &&
                       single_of(data->speed).bits() == single_bits(entry.single("speed")),
                   entry.key + " times its trips from the same speed");
        }

        if (const auto* steering = components.get_component<GroundSteering>(entity)) {
            ++ground;
            const auto motion = entry.object.get("steering");
            verify(motion.has_value(), entry.key + " has steering data");
            const Entry part{*motion, entry.key + ".steering"};
            const auto same = [&](const char* field, Fixed catalog, auto held) {
                part.length(field, catalog);
                part.length(field, fixed_of_number(held));
            };
            same("acceleration", fixed_of_number(prototype.steering_acceleration), steering->acceleration);
            same("deceleration", fixed_of_number(prototype.steering_deceleration), steering->deceleration);
            same("turn_rate", fixed_of_number(prototype.steering_turn_rate), steering->turn_rate);
            same("turn_rate_at_speed", fixed_of_number(prototype.steering_turn_rate_at_speed), steering->turn_rate_at_speed);
            same("minimum_turn_radius", fixed_of_number(prototype.steering_minimum_turn_radius), steering->minimum_turn_radius);
            same("max_reverse_speed", fixed_of_number(prototype.steering_max_reverse_speed), steering->max_reverse_speed);
            same("reverse_preference_threshold", fixed_of_number(prototype.steering_reverse_preference_threshold),
                 steering->reverse_preference_threshold);
            same("steering_response", fixed_of_number(prototype.steering_response), steering->steering_response);
            same("maneuver_turn_rate", fixed_of_number(prototype.steering_maneuver_turn_rate), steering->maneuver_turn_rate);
            entry.length("footprint_radius", fixed_of_number(steering->footprint_radius), 4);
            // Separation asks whether a unit may back away: the cosine of its reversing angle.
            verify(mow::sim::cos(steering->reverse_preference_angle) ==
                       mow::sim::cos(fx_angle(part.single("reverse_preference_threshold"))),
                   entry.key + " backs away within the same angle");
        }
    });
    verify(ground > 15 && air > 5 && sea > 3, "ground, air and sea units were all checked");
}

TEST(unit_numbers_faction_stocks_and_rates_are_the_datas_figures) {
    const auto& elite = get_faction_start_data().at(FactionId::ELITE_PRECISION);
    verify(elite.start_material.raw() == 5000000000 && elite.start_energy.raw() == 3000000000, "elite stocks");
    verify(elite.production_bonus_metal.raw() == 100000 && elite.production_bonus_energy.raw() == 150000 &&
               elite.unit_cost_discount.raw() == 100000, "elite rates");
    const auto& industrial = get_faction_start_data().at(FactionId::INDUSTRIAL_EXPERIMENTAL);
    verify(industrial.production_bonus_energy.raw() == 120000 && industrial.unit_cost_discount.raw() == 0, "industrial rates");
}
