#include "content/content_hash.hpp"

#include <algorithm>
#include <bit>
#include <map>
#include <optional>
#include <vector>

#include "mod/mod_manifest.hpp"
#include "mow/sim/bytes.hpp"
#include "mow/sim/hash.hpp"

namespace rts::content {

namespace {

// Raise it when the bytes below change: two builds that write differently must not agree by chance.
constexpr std::uint32_t kContentHashScheme = 1;

// Writes values in one fixed form. Each struct is taken apart with a structured binding, so a
// field added to a definition and not written here does not compile.
class Canonical {
public:
    mow::sim::ByteWriter out;

    void put(bool value) { out.boolean(value); }
    void put(int value) { out.i64(value); }
    void put(std::uint8_t value) { out.u8(value); }
    void put(std::uint16_t value) { out.u16(value); }
    void put(std::uint32_t value) { out.u32(value); }
    void put(std::uint64_t value) { out.u64(value); }
    void put(Fixed value) { out.i64(value.raw()); }
    void put(Amount value) { out.i64(value.raw()); }
    void put(mow::sim::Angle value) { out.u32(value.turn32); }
    void put(legacy::Single value) { out.u32(value.bits()); }
    void put(const std::string& value) {
        count(value.size());
        for (const char c : value) out.u8(static_cast<std::uint8_t>(c));
    }
    void put(UnitType value) { out.u8(static_cast<std::uint8_t>(value)); }
    void put(FactionId value) { out.u8(static_cast<std::uint8_t>(value)); }
    void put(SeizureCapability value) { out.u8(static_cast<std::uint8_t>(value)); }
    void put(AIDoctrine::UnitPreference value) { out.u8(static_cast<std::uint8_t>(value)); }
    void put(ScenarioSite::Kind value) { out.u8(static_cast<std::uint8_t>(value)); }
    // Anything not named above must not slip through by turning into a number.
    template <class T>
    void put(T value) = delete;

    template <class T>
    void put(const std::vector<T>& values) {
        count(values.size());
        for (const auto& value : values) put(value);
    }
    template <class Key, class Value>
    void put(const std::map<Key, Value>& values) {   // in the order of the keys
        count(values.size());
        for (const auto& [key, value] : values) {
            put(key);
            put(value);
        }
    }
    template <class... T>
    void all(const T&... values) { (put(values), ...); }

    void put(const WeaponProfile& weapon) {
        const auto& [damage, range, reload, speed, blast, lead, hits_ground, hits_air, ceiling] = weapon;
        all(damage, range, reload, speed, blast, lead, hits_ground, hits_air, ceiling);
    }
    void put(const UnitPrototype& unit) {
        const auto& [name, material_cost, build_time, hp, speed, range, view_range, type, faction, research, is_naval,
                     is_aircraft, requires_runway, payload, operational_range, operational_energy, operational_material,
                     airborne_ticks, loiter_ticks, flight_altitude, energy_rate, material_rate, visual_id, content_id, key,
                     nato_symbol, strategic_icon, construction_unit, support_unit, airdrop, cargo_transport, fuel_per_km, weapon,
                     capabilities, acceleration, deceleration, turn_rate, turn_rate_at_speed, turn_radius, reverse_speed,
                     reverse_threshold, reverse_angle, response, maneuver_turn_rate, can_pivot, intel_range, footprint,
                     soldiers, echelon, figures, submerged, group_size] = unit;
        all(name, material_cost, build_time, hp, speed, range, view_range, type, faction, research, is_naval, is_aircraft,
            requires_runway, payload, operational_range, operational_energy, operational_material, airborne_ticks,
            loiter_ticks, flight_altitude, energy_rate, material_rate, visual_id, content_id, key, nato_symbol,
            strategic_icon, construction_unit, support_unit, airdrop, cargo_transport, fuel_per_km, weapon, capabilities, acceleration,
            deceleration, turn_rate, turn_rate_at_speed, turn_radius, reverse_speed, reverse_threshold, reverse_angle,
            response, maneuver_turn_rate, can_pivot, intel_range, footprint, soldiers, echelon, figures, submerged,
            group_size);
    }
    void put(const FactionStartData& side) {
        const auto& [faction, name, material, energy, units, bonus_metal, bonus_energy, discount] = side;
        all(faction, name, material, energy, units, bonus_metal, bonus_energy, discount);
    }
    void put(const ResearchProject& project) {
        const auto& [id, name, prerequisites, per_tick, total, ticks, completed, unlocks] = project;
        all(id, name, prerequisites, per_tick, total, ticks, completed, unlocks);
    }
    void put(const RoadSettings& roads) {
        const auto& [width, cost, base_seconds, seconds_per_meter, traversal] = roads;
        all(width, cost, base_seconds, seconds_per_meter, traversal);
    }
    void put(const OffRoadSettings& off_road) {
        const auto& [wear, road_share, energy, material, penalty, most_penalty, factors] = off_road;
        all(wear, road_share, energy, material, penalty, most_penalty, factors);
    }
    void put(const AIDoctrine& style) {
        const auto& [key, name, first_wave, wave_growth, max_wave, home_guard, defence_radius, preference, scouts, stick,
                     first_recon, recon_interval, queue_depth, save_for_recon, only_known] = style;
        all(key, name, first_wave, wave_growth, max_wave, home_guard, defence_radius, preference, scouts, stick,
            first_recon, recon_interval, queue_depth, save_for_recon, only_known);
    }
    void put(const AIDifficulty& level) {
        const auto& [key, name, decision, reaction, orders, retreat, retask] = level;
        all(key, name, decision, reaction, orders, retreat, retask);
    }
    void put(const AIDoctrineCatalog& ai) {
        const auto& [default_doctrine, default_difficulty, doctrines, difficulties] = ai;
        all(default_doctrine, default_difficulty, doctrines, difficulties);
    }

    void put(const ScenarioLandmass& land) {
        const auto& [id, x, y, width, height] = land;
        all(id, x, y, width, height);
    }
    void put(const ScenarioEngineerSearch& search) {
        const auto& [gate, step, rings] = search;
        all(gate, step, rings);
    }
    void put(const ScenarioAssault& assault) {
        const auto& [min_x, min_y, max_x, max_y, first, growth, most] = assault;
        all(min_x, min_y, max_x, max_y, first, growth, most);
    }
    void put(const ScenarioSide& side) {
        const auto& [faction, is_ai, x, y, engineer, search, doctrine, difficulty, has_assault, assault] = side;
        all(faction, is_ai, x, y, engineer, search, doctrine, difficulty, has_assault, assault);
    }
    void put(const ScenarioSite& site) {
        const auto& [id, kind, x, y, amount, owner] = site;
        all(id, kind, x, y, amount, owner);
    }
    void put(const ScenarioPort& port) {
        const auto& [id, quay_x, quay_y, berth_x, berth_y, entry_x, entry_y, owner] = port;
        all(id, quay_x, quay_y, berth_x, berth_y, entry_x, entry_y, owner);
    }
    void put(const ScenarioRoute& route) {
        const auto& [faction, mode, entry_x, entry_y, terminal_x, terminal_y] = route;
        all(faction, mode, entry_x, entry_y, terminal_x, terminal_y);
    }
    void put(const ScenarioPowerNode& node) {
        const auto& [id, kind, x, y, owner, output, demand] = node;
        all(id, kind, x, y, owner, output, demand);
    }
    void put(const ScenarioPowerLine& line) {
        const auto& [id, from, to, kind, owner, via] = line;
        all(id, from, to, kind, owner, via);
    }
    void put(const ScenarioVictory& victory) {
        const auto& [type, sites, required, hold] = victory;
        all(type, sites, required, hold);
    }
    void put(const LayoutBuildingType& type) {
        const auto& [id, x, y, z, weight, zone, most, least] = type;
        all(id, x, y, z, weight, zone, most, least);
    }
    void put(const LayoutCluster& cluster) {
        const auto& [x, y, spread_x, spread_y, houses, seed] = cluster;
        all(x, y, spread_x, spread_y, houses, seed);
    }
    void put(const LayoutDefinition& layout) {
        const auto& [present, seed, map_size_km, map_scale, stretch, merge, min_angle, bow, bow_max, road_min,
                     road_max, clearance, per_km2, most, spacing, keep_clear, edge_percent, spread_min_x,
                     spread_max_x, spread_min_y, spread_max_y, count_min, count_max, first_seed, building_clear,
                     corridor_clear, support_limit, block_radius, setback, gap, block_depth, scale_min, scale_max,
                     feeder_id, feeder_max, feeder_min, building_types, clusters] = layout;
        all(present, seed, map_size_km, map_scale, stretch, merge, min_angle, bow, bow_max, road_min, road_max,
            clearance, per_km2, most, spacing, keep_clear, edge_percent, spread_min_x, spread_max_x, spread_min_y,
            spread_max_y, count_min, count_max, first_seed, building_clear, corridor_clear, support_limit,
            block_radius, setback, gap, block_depth, scale_min, scale_max, feeder_id, feeder_max, feeder_min,
            building_types, clusters);
    }
    void put(const ScenarioDefinition& scenario) {
        const auto& [id, width, height, landmasses, terrain_path, terrain_scale, materials, fuel, zone_radius, sides, sites,
                     power_nodes, power_lines, ports, routes, forces_by_transport, burn_fuel, victory, layout] = scenario;
        // The path is where this machine keeps the file; its samples are written apart.
        const bool has_terrain = !terrain_path.empty();
        all(id, width, height, landmasses, has_terrain, terrain_scale, materials, fuel, zone_radius, sides, sites,
            power_nodes, power_lines, ports, routes, forces_by_transport, burn_fuel, victory, layout);
    }
    void put(const HeightfieldDefinition& field) {
        const auto& [width, height, heights] = field;
        all(width, height, heights);
    }

    // Which figures there are is the list in data/balance_rules.hpp; this is its visitor.
    template <class Body>
    void group(const char*, Body&& body) { body(); }
    void length(const char*, const Fixed& value, Fixed, Fixed) { put(value); }
    void amount(const char*, const Amount& value, Amount, Amount) { put(value); }
    void ticks(const char*, const std::uint32_t& value, std::uint32_t, std::uint32_t) { put(value); }
    void count(const char*, const int& value, int, int) { put(value); }
    void unit(const char*, const int& id, const UnitType& type) { all(id, type); }
    void flag(const char*, const bool& value) { put(value); }
    void angle(const char*, const Fixed& radians, const mow::sim::Angle& binary, Fixed, Fixed) { all(radians, binary); }

    void count(std::size_t size) { out.u32(static_cast<std::uint32_t>(size)); }
};

// The figures of a mod's unit that spawning it reads. They are still held in floating point, so
// their bits are hashed: the same bits wherever the same text was read.
void put_mod_units(Canonical& bytes, const ModManager* mods) {
    std::vector<const GeneratedUnitDefinition*> units;
    if (mods) {
        for (const GeneratedUnitDefinition& unit : mods->generated_units()) units.push_back(&unit);
    }
    std::sort(units.begin(), units.end(),   // total-order: a content id is loaded once
              [](const auto* a, const auto* b) { return a->content.id < b->content.id; });
    bytes.count(units.size());
    for (const GeneratedUnitDefinition* unit : units) {
        const auto& [content, name, source_path, mesh_path, health, speed, view_range, attack_range, attack_damage,
                     attack_cooldown, movement_type] = *unit;
        bytes.all(content.id, name, movement_type);
        for (const float figure : {health, speed, view_range, attack_range, attack_damage, attack_cooldown}) {
            bytes.put(std::bit_cast<std::uint32_t>(figure));
        }
    }
}

}  // namespace

GameDefinitions simulation_definitions() {
    return {balance_rules(),     get_unit_prototypes(),   get_faction_start_data(), get_research_projects(),
            get_road_settings(), get_off_road_settings(), get_ai_doctrines()};
}

GameDefinitions read_definitions(DefinitionSource& source) {
    GameDefinitions definitions;
    definitions.balance = source.balance();
    definitions.units = source.unit_catalog();
    definitions.factions = source.faction_start_data();
    definitions.research = source.research_projects();
    definitions.roads = source.road_settings();
    definitions.off_road = source.off_road_settings();
    definitions.ai = source.ai_doctrines();
    return definitions;
}

ContentHash content_hash(const GameDefinitions& definitions, const ScenarioDefinition& scenario,
                         const HeightfieldDefinition* terrain, const ModManager* mods) {
    Canonical bytes;
    for (const char letter : {'M', 'O', 'W', 'C'}) bytes.out.u8(static_cast<std::uint8_t>(letter));
    bytes.out.u32(kContentHashScheme);
    const auto& [balance, units, factions, research, roads, off_road, ai] = definitions;
    visit_figures(balance, bytes);
    bytes.all(units, factions, research, roads, off_road, ai, scenario);
    bytes.put(terrain != nullptr);
    if (terrain) bytes.put(*terrain);
    put_mod_units(bytes, mods);
    return mow::sim::sha256(bytes.out.data());
}

ContentHash match_content_hash(const ScenarioDefinition& scenario, const ModManager* mods) {
    std::optional<HeightfieldDefinition> terrain;
    if (!scenario.terrain_path.empty()) terrain = definition_source().heightfield(scenario.terrain_path);
    return content_hash(simulation_definitions(), scenario, terrain ? &*terrain : nullptr, mods);
}

std::string to_hex(const ContentHash& hash) {
    constexpr char kDigits[] = "0123456789abcdef";
    std::string text;
    text.reserve(hash.size() * 2);
    for (const std::uint8_t byte : hash) {
        text.push_back(kDigits[byte >> 4]);
        text.push_back(kDigits[byte & 0x0F]);
    }
    return text;
}

}  // namespace rts::content
