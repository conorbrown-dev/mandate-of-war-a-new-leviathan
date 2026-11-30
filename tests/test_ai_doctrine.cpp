#include "test_framework.hpp"
#include "ai/ai_doctrine.hpp"
#include "content/definitions.hpp"
#include "content/json/json_parser.hpp"
#include "content/match_record_reader.hpp"
#include "edge/numbers.hpp"
#include "ecs/components/faction.hpp"
#include "simulation/simulation.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {
void verify(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

// The AI's times as ticks, and its radius and health share as the rules take them. Each takes either
// kind of number, so the pins below were run against the single-precision file first.
Amount amount_of(Amount value) { return value; }
Amount amount_of(float value) { return fx_amount(value); }
Fixed length_of(Fixed value) { return value; }
Fixed length_of(float value) { return fx(value); }
uint32_t seconds_as_ticks(float seconds) { return static_cast<uint32_t>(std::lround(seconds * 20.0f)); }
template <typename Style>
std::array<uint32_t, 2> flight_ticks(const Style& style) {
    if constexpr (requires { style.first_recon_flight_ticks; }) {
        return {style.first_recon_flight_ticks, style.recon_flight_interval_ticks};
    } else {
        return {seconds_as_ticks(style.first_recon_flight_seconds), seconds_as_ticks(style.recon_flight_interval_seconds)};
    }
}
template <typename Level>
std::array<uint32_t, 3> level_ticks(const Level& level) {
    if constexpr (requires { level.decision_ticks; }) {
        return {level.decision_ticks, level.reaction_ticks, level.scout_retask_ticks};
    } else {
        return {seconds_as_ticks(level.decision_seconds), seconds_as_ticks(level.reaction_seconds),
                seconds_as_ticks(level.scout_retask_seconds)};
    }
}

void place_unit(Simulation& simulation, EntityId unit, float x, float y) {
    auto* position = test_access(simulation).component_manager().get_component<Position>(unit);
    position->x = fx(x);
    position->y = fx(y);
    test_access(simulation).spatial_grid().update(unit, fx(x), fx(y));
}

const AIDoctrine& doctrine(const char* key) {
    const auto* found = find_ai_doctrine(key);
    if (!found) throw std::runtime_error("missing doctrine");
    return *found;
}

const AIDifficulty& difficulty(const char* key) {
    const auto* found = find_ai_difficulty(key);
    if (!found) throw std::runtime_error("missing difficulty");
    return *found;
}

constexpr float kHomeY = 3000.0f;

// Two command posts 3 km apart on open ground. The AI's engineer is kept
// back to claim sites, so every later unit is free for the AI's plans.
struct Front {
    Simulation simulation;
    EntityId player_post = INVALID_ENTITY;
    EntityId enemy_post = INVALID_ENTITY;

    explicit Front(const char* style = "balanced", const char* level = "normal") {
        test_access(simulation).configure_world_size(fx(40000.0f), fx(40000.0f));
        simulation.start();
        test_access(simulation).ai_manager().set_doctrine(doctrine(style));
        test_access(simulation).ai_manager().set_difficulty(difficulty(level));
        player_post = test_access(simulation).create_faction_base(FactionId::ELITE_PRECISION, fx(0.0f), fx(0.0f));
        enemy_post = test_access(simulation).create_faction_base(FactionId::MASS_WARFARE, fx(0.0f), fx(kHomeY));
        test_access(simulation).begin_match(player_post, enemy_post);
        const EntityId engineer = test_access(simulation).create_unit_with_type(fx(40.0f), fx(kHomeY + 60.0f),
            UnitType::INDUSTRIAL_ENGINEERING, FactionId::MASS_WARFARE);
        test_access(simulation).stop_unit(engineer);
    }
    ~Front() { simulation.stop(); }

    AIManager& ai() { return test_access(simulation).ai_manager(); }
    void run(int ticks) { for (int tick = 0; tick < ticks; ++tick) simulation.step(); }
    EntityId spawn_tank(float offset) {
        const EntityId id = test_access(simulation).create_unit_with_type(fx(offset), fx(kHomeY - 60.0f), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
        test_access(simulation).stop_unit(id);
        return id;
    }
    void fund(float materials) {
        auto& production = test_access(simulation).production_manager();
        production.storages().at(production.faction_storage(FactionId::MASS_WARFARE)).tactical.materials.current = fx_amount(materials);
    }
    std::map<int, int> fighters_by_type() {
        std::map<int, int> counts;
        for (const EntityId unit : simulation.get_entity_list()) {
            const auto* faction = test_access(simulation).component_manager().get_component<Faction>(unit);
            const auto* data = test_access(simulation).component_manager().get_component<UnitData>(unit);
            if (faction && faction->faction_id == FactionId::MASS_WARFARE && data && (data->unit_type == 3 || data->unit_type == 4 || data->unit_type == 5)) {
                ++counts[data->unit_type];
            }
        }
        return counts;
    }
};
} // namespace

TEST(ai_styles_and_difficulties_load_from_data) {
    const auto& catalog = get_ai_doctrines();
    for (const char* key : {"balanced", "swarm", "turtle", "tech"}) verify(find_ai_doctrine(key) != nullptr, "each style is listed");
    for (const char* key : {"easy", "normal", "hard"}) verify(find_ai_difficulty(key) != nullptr, "each difficulty is listed");
    verify(catalog.default_doctrine == "balanced" && catalog.default_difficulty == "normal", "balanced on normal is the default");
    AIManager fresh;
    verify(fresh.doctrine().key == "balanced" && fresh.difficulty().key == "normal", "a new AI starts on the defaults");
    verify(doctrine("swarm").unit_preference == AIDoctrine::UnitPreference::CHEAPEST, "swarm buys cheap");
    verify(doctrine("tech").unit_preference == AIDoctrine::UnitPreference::STRONGEST, "tech buys the best");
    verify(doctrine("turtle").home_guard > 0 && doctrine("turtle").attack_only_known_enemy, "turtle guards home and waits");
    verify(doctrine("swarm").paradrop_stick > doctrine("balanced").paradrop_stick &&
           doctrine("balanced").paradrop_stick > doctrine("turtle").paradrop_stick, "swarm drops the biggest stick and turtle the smallest");
    for (const auto& style : catalog.doctrines) {
        verify(style.paradrop_stick >= 1 && style.paradrop_stick <= balance_rules().transport.max_paradrop_stick, "every style's stick is within the native limit");
    }
}

// The simulation holds no style of its own: a new manager, and a match that has just started, play
// the data's default style and difficulty.
TEST(an_ai_with_no_style_of_its_own_plays_the_datas_defaults) {
    const AIDoctrine& style = default_ai_doctrine();
    const AIDifficulty& level = default_ai_difficulty();
    AIManager fresh;
    verify(fresh.state().doctrine.key.empty() && fresh.state().difficulty.key.empty(), "nothing is taken until it is asked for");
    verify(fresh.doctrine().key == style.key && fresh.difficulty().key == level.key, "the defaults are in force");
    Simulation simulation;
    simulation.start();
    test_access(simulation).ai_manager().set_doctrine(doctrine("swarm"));
    test_access(simulation).ai_manager().set_difficulty(difficulty("hard"));
    simulation.reset();
    const AiState& state = test_access(simulation).ai_manager().state();
    verify(state.doctrine.key == style.key && state.doctrine.name == style.name &&
           state.doctrine.scouts_wanted == style.scouts_wanted && state.doctrine.queue_depth == style.queue_depth &&
           state.doctrine.recon_flight_interval_ticks == style.recon_flight_interval_ticks, "a new match starts on the default style");
    verify(state.difficulty.key == level.key && state.difficulty.retreat_health == level.retreat_health &&
           state.decision_interval_ticks == level.decision_ticks, "and the default difficulty");
}

TEST(every_shipped_ai_style_and_difficulty_gives_the_same_ticks_and_figures) {
    struct Style { const char* key; int64_t radius; uint32_t first, interval; };
    for (const Style& wanted : {Style{"balanced", 1500, 1200, 2400}, Style{"swarm", 1200, 1800, 3600},
                                Style{"turtle", 3000, 1200, 2400}, Style{"tech", 2000, 900, 1800}}) {
        const AIDoctrine& style = doctrine(wanted.key);
        verify(length_of(style.defence_radius) == Fixed::from_int(wanted.radius), "the defence radius");
        verify(flight_ticks(style) == std::array<uint32_t, 2>{wanted.first, wanted.interval}, "the recon flight times");
    }
    struct Level { const char* key; uint32_t decision, reaction, retask; int64_t retreat_millionths; };
    for (const Level& wanted : {Level{"easy", 60, 160, 2400, 0}, Level{"normal", 20, 0, 1200, 300000},
                                Level{"hard", 10, 0, 800, 400000}}) {
        const AIDifficulty& level = difficulty(wanted.key);
        verify(level_ticks(level) == std::array<uint32_t, 3>{wanted.decision, wanted.reaction, wanted.retask},
               "the decision, reaction and retasking times");
        verify(amount_of(level.retreat_health).raw() == wanted.retreat_millionths, "the retreat share of health");
        AIManager manager;
        manager.set_difficulty(level);
        verify(manager.state().decision_interval_ticks == wanted.decision, "the AI decides that often");
    }
    // A file's own times round to the nearest tick, halves up, as the single-precision sum did.
    std::string file = read_game_data("ai_doctrines.json");
    const std::string field = "\"reaction_seconds\": 8.0";
    for (const auto& [seconds, ticks] : {std::pair<const char*, uint32_t>{"0.12", 2}, {"0.125", 3}, {"0.074", 1}, {"0.025", 1},
                                         {"0.024", 0}, {"2.675", 54}, {"119.975", 2400}, {"1.0249", 20}}) {
        std::string changed = file;
        changed.replace(changed.find(field), field.size(), std::string("\"reaction_seconds\": ") + seconds);
        const auto catalog = parse_ai_doctrines(changed);
        verify(level_ticks(catalog.difficulties.front())[1] == ticks, "a written time rounds as it did");
        verify(ticks == seconds_as_ticks(std::stof(seconds)), "and the table is single precision's own rounding");
    }
}

TEST(a_broken_ai_style_file_is_refused) {
    const std::string good = read_game_data("ai_doctrines.json");
    verify(parse_ai_doctrines(good).doctrines.size() == 4, "the shipped file parses");
    const auto refuses = [](const std::string& json) {
        try {
            parse_ai_doctrines(json);
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };
    std::string unknown = good;
    unknown.replace(unknown.find("\"cheapest\""), 10, "\"lavish\"");
    verify(refuses(unknown), "an unknown unit preference is refused");
    std::string missing = good;
    missing.replace(missing.find("\"home_guard\""), 12, "\"home_gaurd\"");
    verify(refuses(missing), "a misspelt field is refused");
    std::string bad_default = good;
    bad_default.replace(bad_default.find("\"default_difficulty\": \"normal\""), 30, "\"default_difficulty\": \"brutal\"");
    verify(refuses(bad_default), "a default that names nothing is refused");
}

TEST(a_new_simulation_puts_the_ai_back_on_the_defaults) {
    Simulation simulation;
    simulation.start();
    test_access(simulation).ai_manager().set_doctrine(doctrine("swarm"));
    test_access(simulation).ai_manager().set_difficulty(difficulty("easy"));
    simulation.stop();
    simulation.start();
    verify(test_access(simulation).ai_manager().doctrine().key == "balanced", "the style does not leak into the next match");
    verify(test_access(simulation).ai_manager().difficulty().key == "normal", "nor does the difficulty");
    simulation.stop();
}

TEST(the_balanced_style_keeps_the_briefings_wave_numbers) {
    Front front("balanced");
    front.ai().configure_assault(fx(-1500.0f), fx(-500.0f), fx(1500.0f), fx(3500.0f), 3, 2, 5);
    verify(front.ai().next_wave_size() == 3, "the first wave is the briefing's size");
}

TEST(a_style_with_its_own_waves_replaces_the_briefings) {
    Front front("swarm");
    front.ai().configure_assault(fx(-1500.0f), fx(-500.0f), fx(1500.0f), fx(3500.0f), 6, 4, 24);
    verify(front.ai().next_wave_size() == 4, "a swarm attacks with small waves");
    for (int unit = 0; unit < 4; ++unit) front.spawn_tank(static_cast<float>(unit) * 20.0f);
    front.run(25);
    verify(front.ai().waves_launched() == 1, "four units are enough for a swarm wave");
    verify(front.ai().next_wave_size() == 6, "the next swarm wave grows by two");
    front.ai().set_doctrine(doctrine("turtle"));
    verify(front.ai().next_wave_size() == 18, "a change of style resizes the next wave from the waves already sent");
}

TEST(a_swarm_buys_its_cheapest_units_and_tech_its_strongest) {
    for (const char* style : {"swarm", "tech"}) {
        Front front(style);
        front.ai().configure_assault(fx(-6000.0f), fx(-6000.0f), fx(6000.0f), fx(6000.0f), 100, 4, 200);
        front.fund(20000.0f);
        front.run(20 * 90);
        const auto counts = front.fighters_by_type();
        const bool swarm = std::string(style) == "swarm";
        const int wanted = swarm ? 3 : 4;
        int total = 0;
        for (const auto& [type, count] : counts) total += count;
        verify(total >= 5, "the AI builds a fighting line");
        verify(counts.contains(wanted) && counts.at(wanted) == total,
               swarm ? "a swarm builds only its cheapest tank" : "tech builds only its strongest vehicle");
    }
}

TEST(a_mixed_style_builds_every_fighting_unit) {
    Front front("turtle");
    front.ai().configure_assault(fx(-6000.0f), fx(-6000.0f), fx(6000.0f), fx(6000.0f), 100, 4, 200);
    front.fund(20000.0f);
    front.run(20 * 90);
    verify(front.fighters_by_type().size() == 3, "the turtle mixes tanks, assault vehicles and anti-air");
}

TEST(a_turtle_keeps_a_home_guard_and_waits_until_it_has_found_the_enemy) {
    Front front("turtle");
    front.ai().configure_assault(fx(-6000.0f), fx(-6000.0f), fx(6000.0f), fx(6000.0f), 6, 4, 24);
    std::vector<EntityId> tanks;
    for (int unit = 0; unit < 22; ++unit) tanks.push_back(front.spawn_tank(static_cast<float>(unit % 11) * 20.0f - 100.0f + (unit / 11) * 5.0f));
    front.run(20 * 5);
    verify(front.ai().waves_launched() == 0, "a turtle does not march out blind");
    int guards = 0;
    for (const EntityId tank : tanks) guards += front.ai().is_home_guard(tank) ? 1 : 0;
    verify(guards == doctrine("turtle").home_guard, "the home guard is filled first");
    // Far from home, one of its tanks glimpses a player tank, which then drives off.
    const EntityId stray = test_access(front.simulation).create_unit_with_type(fx(5000.0f), fx(kHomeY + 100.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION);
    test_access(front.simulation).stop_unit(stray);
    place_unit(front.simulation, tanks.back(), 5000.0f, kHomeY);
    front.run(10);
    verify(front.simulation.last_known(FactionId::MASS_WARFARE).contains(stray), "the turtle sights the enemy");
    place_unit(front.simulation, stray, 9000.0f, 9000.0f);
    place_unit(front.simulation, tanks.back(), 0.0f, kHomeY - 60.0f);
    front.run(20 * 3);
    verify(front.simulation.last_known(FactionId::MASS_WARFARE).contains(stray), "it remembers where it saw the enemy");
    verify(front.ai().waves_launched() == 1, "once the enemy has been found, a full wave goes");
    for (const EntityId tank : tanks) {
        if (front.ai().is_home_guard(tank)) verify(!front.ai().is_committed(tank), "the home guard never joins a wave");
    }
}

TEST(an_easy_ai_takes_time_to_react_to_a_new_contact) {
    for (const char* level : {"normal", "easy"}) {
        Front front("balanced", level);
        front.ai().configure_assault(fx(-1500.0f), fx(-500.0f), fx(1500.0f), fx(3500.0f), 100, 4, 200);
        front.spawn_tank(0.0f);
        front.run(20 * 4);
        // In sight of the command post, out of reach of any gun.
        const EntityId raider = test_access(front.simulation).create_unit_with_type(fx(0.0f), fx(kHomeY - 350.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION);
        test_access(front.simulation).stop_unit(raider);
        front.run(20 * 4);
        const auto early = front.ai().get_enemy_units();
        const bool reacted_early = std::find(early.begin(), early.end(), raider) != early.end();
        if (std::string(level) == "normal") {
            verify(reacted_early, "a normal AI acts on a contact within seconds");
            continue;
        }
        verify(!reacted_early, "an easy AI has not yet taken in the contact after four seconds");
        verify(front.simulation.is_visible_to(FactionId::MASS_WARFARE, raider), "although it is in plain sight");
        front.run(20 * 9);
        const auto late = front.ai().get_enemy_units();
        verify(std::find(late.begin(), late.end(), raider) != late.end(), "it reacts once its reaction time has passed");
    }
}

TEST(a_slow_commander_orders_only_so_many_units_at_a_time) {
    Front front;
    AIDifficulty limited = difficulty("normal");
    limited.orders_per_decision = 2;
    front.ai().set_difficulty(limited);
    front.ai().configure_assault(fx(-6000.0f), fx(-6000.0f), fx(6000.0f), fx(6000.0f), 6, 4, 24);
    std::vector<EntityId> wave;
    for (int unit = 0; unit < 6; ++unit) wave.push_back(front.spawn_tank(static_cast<float>(unit) * 20.0f));
    const auto moving = [&] {
        int count = 0;
        for (const EntityId unit : wave) count += front.simulation.has_move_target(unit) ? 1 : 0;
        return count;
    };
    front.run(22);
    verify(front.ai().waves_launched() == 1, "the wave launches");
    verify(moving() == 2, "only two units get orders in the first decision");
    front.run(20 * 3);
    verify(moving() == 6, "the rest are reached in later decisions");
}

TEST(the_ai_orders_a_paid_paradrop_only_onto_ground_it_currently_watches) {
    Front front;
    test_access(front.simulation).set_forces_by_transport(true);
    front.ai().configure_assault(fx(-2000.0f), fx(-1000.0f), fx(2000.0f), fx(4000.0f), 100, 4, 200);
    front.fund(20000.0f);
    front.run(20);
    verify(front.ai().paradrops_ordered() == 0, "no blind paradrop before contact");

    const EntityId target = test_access(front.simulation).create_unit_with_type(fx(0.0f), fx(750.0f),
        static_cast<UnitType>(13), FactionId::ELITE_PRECISION);
    const EntityId spotter = test_access(front.simulation).create_unit_with_type(fx(0.0f), fx(1050.0f),
        static_cast<UnitType>(15), FactionId::MASS_WARFARE);
    test_access(front.simulation).stop_unit(target);
    test_access(front.simulation).stop_unit(spotter);
    front.fund(0.0f);
    front.run(20);
    verify(front.ai().paradrops_ordered() == 0, "visible contact cannot waive the Materials cost");
    front.fund(20000.0f);
    front.run(40);
    verify(front.ai().paradrops_ordered() == 1, "AI orders one scout paradrop after seeing a forward contact");
    const auto& commands = front.simulation.command_log();
    const auto order = std::find_if(commands.begin(), commands.end(), [](const InputCommand& command) {
        return command.player_id == static_cast<uint8_t>(FactionId::MASS_WARFARE) &&
               (command.extra & Simulation::PARADROP_ORDER_FLAG) != 0;
    });
    verify(order != commands.end(), "the AI uses the recorded player paradrop command");
    // Copied now: the log grows as the simulation runs on, which invalidates `order`.
    const uint32_t order_extra = order->extra;
    verify(front.simulation.can_see(FactionId::MASS_WARFARE, fx(order->target_x), fx(order->target_y)),
           "the selected flank point is currently watched");
    verify(front.simulation.inbound_count(FactionId::MASS_WARFARE) == 1 &&
           std::any_of(front.simulation.inbound_forces().begin(), front.simulation.inbound_forces().end(),
               [](const Simulation::InboundForce& force) {
                   return force.faction == FactionId::MASS_WARFARE && force.airdrop && force.type == static_cast<UnitType>(15);
               }), "the paid scout is in the shared cargo delivery pipeline");
    front.run(20 * 5);
    verify(front.ai().paradrops_ordered() == 1, "contact does not trigger a drop every decision");
    verify(std::any_of(front.simulation.inbound_forces().begin(), front.simulation.inbound_forces().end(),
               [](const Simulation::InboundForce& force) { return force.airdrop && force.count == doctrine("balanced").paradrop_stick; }),
           "the drop carries the stick its style asks for");
    verify(((order_extra >> Simulation::PARADROP_COUNT_SHIFT) & 0xFFu) == static_cast<uint32_t>(doctrine("balanced").paradrop_stick),
           "and the recorded order says so");
}

namespace {
// The scene of the test above, parameterised: a visible contact far enough
// forward, then `materials` in the bank. Returns the AI's first drop in the air.
std::optional<Simulation::InboundForce> first_ai_drop(const char* style, float materials_per_scout_price) {
    Front front(style);
    test_access(front.simulation).set_forces_by_transport(true);
    front.ai().configure_assault(fx(-2000.0f), fx(-1000.0f), fx(2000.0f), fx(4000.0f), 100, 4, 200);
    front.fund(0.0f);
    front.run(20);
    const EntityId target = test_access(front.simulation).create_unit_with_type(fx(0.0f), fx(750.0f), static_cast<UnitType>(13), FactionId::ELITE_PRECISION);
    const EntityId spotter = test_access(front.simulation).create_unit_with_type(fx(0.0f), fx(1050.0f), static_cast<UnitType>(15), FactionId::MASS_WARFARE);
    test_access(front.simulation).stop_unit(target);
    test_access(front.simulation).stop_unit(spotter);
    front.run(20);
    const float price = fl(test_access(front.simulation).production_manager().get_unit_metal_cost(FactionId::MASS_WARFARE, static_cast<UnitType>(15)));
    front.fund(price * materials_per_scout_price);
    front.run(40);
    for (const auto& force : front.simulation.inbound_forces()) {
        if (force.faction == FactionId::MASS_WARFARE && force.airdrop) return force;
    }
    return std::nullopt;
}
} // namespace

TEST(each_ai_style_drops_the_stick_its_data_asks_for) {
    for (const auto& style : get_ai_doctrines().doctrines) {
        const auto drop = first_ai_drop(style.key.c_str(), 20.0f);
        verify(drop.has_value(), "a funded AI with a forward contact orders a drop");
        verify(drop->count == style.paradrop_stick, "carrying the stick its style names");
    }
}

TEST(an_ai_short_of_materials_drops_a_smaller_stick_and_never_a_free_one) {
    // Swarm wants four. With money for three and a half scouts, four is refused
    // by the same rule a player meets, so it drops three.
    const auto short_of_four = first_ai_drop("swarm", 3.5f);
    verify(short_of_four.has_value() && short_of_four->count == 3, "money for three and a half scouts buys a stick of three");
    const auto one_only = first_ai_drop("swarm", 1.2f);
    verify(one_only.has_value() && one_only->count == 1, "money for one buys a stick of one");
    const auto broke = first_ai_drop("swarm", 0.5f);
    verify(!broke.has_value(), "and with money for none it drops nothing");
}

namespace {
// The real battlefield and the real starting positions, with a few units on
// each side so there is fighting, scouting and production to record.
struct RecordedBattle {
    Simulation simulation;
    EntityId player_post = INVALID_ENTITY;
    EntityId enemy_post = INVALID_ENTITY;
    std::vector<EntityId> player_tanks;

    // With forces_by_transport, ground forces arrive only at an airfield and
    // each side has a Field Engineer, as on Broken Strait.
    explicit RecordedBattle(bool ai_on, bool forces_by_transport = false) {
        test_access(simulation).configure_world_size(fx(40000.0f), fx(40000.0f));
        test_access(simulation).terrain().load_from_file("godot/project/scenarios/terrain.json");
        test_access(simulation).terrain().set_world_bounds(fx(40000.0f), fx(40000.0f));
        simulation.start();
        test_access(simulation).enable_ai(ai_on);
        test_access(simulation).ai_manager().set_doctrine(doctrine("swarm"));
        player_post = test_access(simulation).create_faction_base(FactionId::ELITE_PRECISION, fx(-12500.0f), fx(0.0f));
        enemy_post = test_access(simulation).create_faction_base(FactionId::MASS_WARFARE, fx(-15000.0f), fx(-6500.0f));
        test_access(simulation).begin_match(player_post, enemy_post);
        test_access(simulation).ai_manager().configure_assault(fx(-19500.0f), fx(-19000.0f), fx(-5500.0f), fx(19000.0f), 6, 4, 24);
        for (int unit = 0; unit < 6; ++unit) {
            player_tanks.push_back(test_access(simulation).create_unit_with_type(fx(-12500.0f + unit * 30.0f), fx(-400.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
            test_access(simulation).create_unit_with_type(fx(-15000.0f + unit * 30.0f), fx(-6200.0f), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
        }
        if (forces_by_transport) {
            test_access(simulation).set_forces_by_transport(true);
            test_access(simulation).set_reinforcement_resources(FactionId::MASS_WARFARE, fx_amount(5000.0f), fx_amount(5000.0f));
            const EntityId engineer = test_access(simulation).create_unit_with_type(fx(-14900.0f), fx(-6300.0f), UnitType::INDUSTRIAL_ENGINEERING, FactionId::MASS_WARFARE);
            test_access(simulation).stop_unit(engineer);
        }
    }
    ~RecordedBattle() { simulation.stop(); }

    // A call from the presentation layer, with the host's numbers. Takes either form of the
    // argument list, so the pin below was run on the double-precision record first.
    template <typename Host>
    static void record_action(Host& host, const char* name, const std::vector<decltype(1.0e6)>& values) {
        if constexpr (requires { host.record_external_action(name, values); }) {
            host.record_external_action(name, values);
        } else {
            std::vector<std::optional<Amount>> numbers;
            for (const auto value : values) numbers.push_back(rts::edge::amount_from(value));
            host.record_external_action(name, numbers);
        }
    }

    // The player's orders. Played back from the record, never repeated by hand.
    void play(int ticks, bool give_orders) {
        for (int tick = 0; tick < ticks; ++tick) {
            if (give_orders && tick == 100) simulation.issue_move_commands(player_tanks, FactionId::ELITE_PRECISION, fx(-14000.0f), fx(-3500.0f), fx(12.0f));
            if (give_orders && tick == 2400) simulation.issue_move_commands(player_tanks, FactionId::ELITE_PRECISION, fx(-15000.0f), fx(-6000.0f), fx(12.0f));
            simulation.step();
        }
    }
};
} // namespace

TEST(a_match_record_holds_every_order_and_regular_state_hashes) {
    RecordedBattle battle(true);
    battle.play(20 * 60, true);
    const auto& record = test_access(battle.simulation).match_record();
    verify(record.recording(), "the record stays open while the match is played");
    verify(record.info().at("ai_doctrine") == "swarm", "the record names the AI style");
    verify(record.commands().size() > 10, "player and AI orders are recorded");
    verify(std::any_of(record.commands().begin(), record.commands().end(), [](const InputCommand& command) {
        return command.player_id == static_cast<uint8_t>(FactionId::ELITE_PRECISION);
    }), "the player's orders are in it");
    verify(std::any_of(record.commands().begin(), record.commands().end(), [](const InputCommand& command) {
        return command.player_id == static_cast<uint8_t>(FactionId::MASS_WARFARE) && command.cmd_type == static_cast<uint8_t>(CommandType::BUILD);
    }), "so are the AI's production orders");
    verify(record.hashes().size() == 60, "a state hash every second");
    verify(record.samples().size() == 6, "a sample every ten seconds");
    verify(record.samples().back().factions[0].fighters == 6, "the samples count the player's army");
    test_access(battle.simulation).apply_damage(battle.enemy_post, fx_amount(1.0e6f));
    battle.play(1, false);
    verify(!record.recording() && record.result() == 0, "the record closes with the result");
    const std::string json = record.to_json();
    verify(data::JsonParser::parse(json).has_value(), "the record is valid JSON");
    std::vector<InputCommand> read;
    verify(content::commands_from_match_record(json, read) && read.size() == record.commands().size(), "the orders read back from the file");
    // A number that no command can hold is refused, not squeezed in.
    const auto one_order = [](const std::string& fields) {
        std::vector<InputCommand> none;
        return content::commands_from_match_record("{\"format_version\": 1, \"commands\": [[" + fields + "]]}", none);
    };
    verify(one_order("5, 1, 2, 7, -32768, 32767, 4294967295"), "the widest numbers a command holds");
    for (const char* fields : {"-0.5, 1, 2, 7, 0, 0, 0", "4294967296, 1, 2, 7, 0, 0, 0", "5, 256, 2, 7, 0, 0, 0",
                               "5, 1, 2, 4294967296, 0, 0, 0", "5, 1, 2, 7, 32767.5, 0, 0", "5, 1, 2, 7, 0, -32769, 0",
                               "5, 1, 2, 7, 0, 0, 4294967296", "5, 1, 2, 7, 0, 0, 1e300"}) {
        verify(!one_order(fields), "a number out of range is refused");
    }
    verify(std::equal(read.begin(), read.end(), record.commands().begin(), [](const InputCommand& a, const InputCommand& b) {
        return a.tick_id == b.tick_id && a.entity_id == b.entity_id && a.player_id == b.player_id && a.cmd_type == b.cmd_type &&
               a.target_x == b.target_x && a.target_y == b.target_y && a.extra == b.extra;
    }), "every field survives the round trip");
}

TEST(a_match_record_writes_the_sides_figures_and_the_hosts_actions) {
    RecordedBattle battle(false);
    test_access(battle.simulation).set_reinforcement_resources(FactionId::ELITE_PRECISION, fx_amount(4321.5f), fx_amount(100.0f));
    RecordedBattle::record_action(battle.simulation, "landing_zone_set",
                                  {1, -12500.25, 2000.0, 0.1, std::numeric_limits<float>::quiet_NaN()});
    battle.play(399, false);
    test_access(battle.simulation).apply_damage(battle.enemy_post, fx_amount(1.0e6f));
    battle.play(1, false);
    const auto record = data::JsonParser::parse(test_access(battle.simulation).match_record().to_json());
    verify(record.has_value(), "the record is valid JSON");
    const auto near_to = [](const data::JsonValue& value, decltype(1.0e6) wanted, decltype(1.0e6) slack) {
        return value.type() == data::JsonValue::Type::Number && std::abs(value.as_number().to_double() - wanted) <= slack;
    };
    verify(near_to(*record->get("match_seconds"), 20.0, 0.00001), "a match of 400 ticks lasted 20 seconds");
    verify(near_to(*record->get("command_position_scale"), 1.0, 0.0), "orders on a 40 km map are in whole metres");
    const auto args = record->get("actions")->as_array().at(0).get("args")->as_array();
    verify(args.size() == 5 && near_to(args[0], 1.0, 0.0) && near_to(args[1], -12500.25, 0.0) && near_to(args[2], 2000.0, 0.0) &&
               near_to(args[3], 0.1, 0.0000001) && args[4].type() == data::JsonValue::Type::Null,
           "the host's numbers are written, and what is not a number is null");

    // The last sample: each side's army centre and stock, as the world stands.
    const auto samples = record->get("samples")->as_array();
    const auto side = samples.back().get("factions")->as_array().at(0).as_array();
    verify(near_to(side[1], 6.0, 0.0), "six fighting units");
    float x = 0.0f, y = 0.0f;
    for (const EntityId tank : battle.player_tanks) {
        x += fl(battle.simulation.get_unit_x(tank));
        y += fl(battle.simulation.get_unit_y(tank));
    }
    verify(near_to(side[3], x / 6.0f, 0.002) && near_to(side[4], y / 6.0f, 0.002), "the centre of the army");
    verify(near_to(side[2], 4321.5, 0.001), "the materials in store");
}

TEST(the_same_match_plays_out_the_same_way_twice) {
    RecordedBattle first(true);
    RecordedBattle second(true);
    first.play(20 * 180, true);
    second.play(20 * 180, true);
    verify(test_access(first.simulation).match_record().hashes() == test_access(second.simulation).match_record().hashes(), "every state hash agrees");
    // The hashes must be able to tell matches apart, or agreement proves nothing.
    RecordedBattle idle(false);
    idle.play(20 * 180, false);
    const auto& played = test_access(first.simulation).match_record().hashes();
    const auto& quiet = test_access(idle.simulation).match_record().hashes();
    verify(played.size() == quiet.size() && played.front() == quiet.front(), "both start from the same state");
    verify(played.back() != quiet.back(), "a match with no orders hashes differently");
}

TEST(a_recorded_match_plays_back_exactly_with_the_ai_switched_off) {
    RecordedBattle original(true);
    original.play(20 * 180, true);
    std::vector<InputCommand> orders;
    verify(content::commands_from_match_record(test_access(original.simulation).match_record().to_json(), orders), "the record reads back");
    RecordedBattle replay(false);
    test_access(replay.simulation).play_back_commands(orders);
    replay.play(20 * 180, false);
    const auto& expected = test_access(original.simulation).match_record().hashes();
    const auto& actual = test_access(replay.simulation).match_record().hashes();
    verify(expected.size() == actual.size(), "the playback is hashed at the same points");
    size_t first_difference = expected.size();
    for (size_t index = 0; index < expected.size(); ++index) {
        if (expected[index] != actual[index]) {
            first_difference = index;
            break;
        }
    }
    if (first_difference != expected.size()) {
        fprintf(stderr, "playback diverged at tick %u\n", expected[first_difference].first);
    }
    verify(first_difference == expected.size(), "the playback matches the original at every hash");
    verify(test_access(replay.simulation).match_record().commands().size() == test_access(original.simulation).match_record().commands().size(),
           "the playback ran exactly the recorded orders");
}

TEST(an_ai_built_airfield_plays_back_from_the_record) {
    RecordedBattle original(true, true);
    original.play(20 * 180, true);
    const auto& territory = test_access(original.simulation).territorial_control_manager();
    verify(test_access(original.simulation).ai_manager().airfield_orders() == 1, "the AI orders one airfield on the real terrain");
    verify(territory.has_active_installation(FactionId::MASS_WARFARE, InstallationType::AIRFIELD), "and it is finished within three minutes");
    const auto& commands = test_access(original.simulation).match_record().commands();
    verify(std::any_of(commands.begin(), commands.end(), [](const InputCommand& command) {
        return command.player_id == static_cast<uint8_t>(FactionId::MASS_WARFARE) &&
               command.cmd_type == static_cast<uint8_t>(CommandType::BUILD) && (command.extra & Simulation::STRUCTURE_ORDER_FLAG) != 0;
    }), "the airfield order is in the record like any other order");
    std::vector<InputCommand> orders;
    verify(content::commands_from_match_record(test_access(original.simulation).match_record().to_json(), orders), "the record reads back");
    RecordedBattle replay(false, true);
    test_access(replay.simulation).play_back_commands(orders);
    replay.play(20 * 180, false);
    verify(test_access(replay.simulation).territorial_control_manager().has_active_installation(FactionId::MASS_WARFARE, InstallationType::AIRFIELD),
           "the playback builds the same airfield with the AI switched off");
    verify(test_access(replay.simulation).match_record().hashes() == test_access(original.simulation).match_record().hashes(),
           "and matches the original at every hash");
}
