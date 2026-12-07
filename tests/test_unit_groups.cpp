// Ground vehicles are ordered in groups: one order builds a whole group, an order to any member
// goes to all of them, and every member (every figure, for infantry) counts toward the unit cap.
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "test_framework.hpp"
#include "simulation/simulation.hpp"
#include "simulation/save_game.hpp"
#include "ecs/components/faction.hpp"
#include "ecs/components/territorial_control.hpp"
#include "ecs/components/unit_group.hpp"
#include "units/unit_groups.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

constexpr UnitType kTank = UnitType::ELITE_MAIN_BATTLE_TANK;
constexpr FactionId kElite = FactionId::ELITE_PRECISION;
// Ids from data/unit_faction_stats.json.
constexpr UnitType kScoutBike = static_cast<UnitType>(15);
constexpr UnitType kReconPlane = static_cast<UnitType>(16);
constexpr UnitType kRifleCompany = static_cast<UnitType>(29);
constexpr UnitType kDestroyer = static_cast<UnitType>(43);

std::vector<EntityId> units_of(Simulation& s, UnitType type) {
    std::vector<EntityId> found;
    for (const EntityId unit : s.get_entity_list()) {
        const auto* data = test_access(s).component_manager().get_component<UnitData>(unit);
        if (data && data->unit_type == static_cast<uint8_t>(type)) found.push_back(unit);
    }
    std::sort(found.begin(), found.end());   // total-order: entity id
    return found;
}

// The default test world is 320 m across, so everything here stands within it.
// A group of tanks standing apart on open ground, grouped as one order would leave them.
std::vector<EntityId> standing_group(Simulation& s, float x, float y) {
    std::vector<EntityId> members;
    for (int index = 0; index < units::group_size(kTank); ++index) {
        const auto id = static_cast<EntityId>(test_access(s).create_unit_with_type(
            fx(x + 15.0f * static_cast<float>(index)), fx(y), kTank, kElite));
        test_access(s).stop_unit(id);
        members.push_back(id);
    }
    units::form_group(test_access(s).component_manager(), members);
    return members;
}

float distance_to(Simulation& s, EntityId unit, float x, float y) {
    return std::hypot(fl(s.get_unit_x(unit)) - x, fl(s.get_unit_y(unit)) - y);
}
}  // namespace

TEST(only_fighting_ground_vehicles_come_in_groups) {
    require(units::group_size(kTank) == 4, "a main battle tank comes four to an order");
    require(units::group_size(kScoutBike) == 4, "so does a scout bike");
    require(units::group_size(kRifleCompany) == 1, "an infantry formation is already a group");
    require(units::group_size(kReconPlane) == 1, "an aircraft is not grouped");
    require(units::group_size(kDestroyer) == 1, "nor is a warship");
    require(units::group_size(static_cast<UnitType>(8)) == 1, "nor an engineer");
    require(units::cap_weight(kRifleCompany) == 12, "a rifle company counts its twelve figures");
    require(units::order_weight(kTank) == 4, "an order of tanks holds four slots");
}

TEST(a_factory_order_builds_a_whole_group_and_charges_for_every_member) {
    Simulation s;
    s.start();
    const auto base = test_access(s).create_faction_base(kElite, fx(-100), fx(0));
    auto p = test_access(s).production_manager();
    test_access(s).set_reinforcement_resources(kElite, fx_amount(5000.0f), fx_amount(3000.0f));
    s.step();
    const auto before = p.storages().at(base).tactical.materials.current;
    const int count_before = s.unit_count(kElite);
    require(s.issue_build_commands({base}, kElite, fx(-90), fx(12), static_cast<int>(kTank)) == 1, "one order is accepted");
    s.step();
    const auto spent = before - p.storages().at(base).tactical.materials.current;
    require(spent == get_unit_prototypes().at(kTank).material_cost * units::group_size(kTank),
            "it is charged four tanks' price, spent " + std::to_string(fl(spent)));
    for (int tick = 0; tick < 20 * 20; ++tick) s.step();
    const auto tanks = units_of(s, kTank);
    require(static_cast<int>(tanks.size()) == units::group_size(kTank), "the whole group rolls out");
    require(s.unit_count(kElite) == count_before + units::group_size(kTank), "and every member counts toward the cap");
    for (const EntityId tank : tanks)
        require(units::group_of(test_access(s).component_manager(), tank) == tanks.front(), "all in one group, named by its first member");
    for (size_t first = 0; first < tanks.size(); ++first)
        for (size_t second = first + 1; second < tanks.size(); ++second)
            require(std::hypot(fl(s.get_unit_x(tanks[first])) - fl(s.get_unit_x(tanks[second])),
                               fl(s.get_unit_y(tanks[first])) - fl(s.get_unit_y(tanks[second]))) > 4.0f,
                    "standing side by side, not on one spot");
}

TEST(an_order_to_one_member_moves_the_whole_group) {
    Simulation s;
    s.start();
    test_access(s).create_faction_base(kElite, fx(-120), fx(-100));
    const auto group = standing_group(s, -60.0f, 60.0f);
    const auto loner = static_cast<EntityId>(test_access(s).create_unit_with_type(fx(-60.0f), fx(120.0f), kTank, kElite));
    test_access(s).stop_unit(loner);
    s.step();
    const size_t accepted = s.issue_move_commands({group[2]}, kElite, fx(100.0f), fx(60.0f), fx(12.0f));
    require(accepted == 1, "the order names one member, accepted " + std::to_string(accepted));
    for (int tick = 0; tick < 20 * 20; ++tick) s.step();
    for (const EntityId member : group)
        require(distance_to(s, member, 100.0f, 60.0f) < 40.0f, "every member drives to the point");
    require(distance_to(s, loner, -60.0f, 120.0f) < 5.0f, "a tank outside the group stays put");
    s.issue_stop_commands({group[0]}, kElite);
    s.step();
    const float x = fl(s.get_unit_x(group[3]));
    for (int tick = 0; tick < 20 * 3; ++tick) s.step();
    require(std::abs(fl(s.get_unit_x(group[3])) - x) < 15.0f, "a stop to one member stops the others");
}

TEST(an_order_naming_several_members_reaches_each_member_once) {
    Simulation s;
    s.start();
    test_access(s).create_faction_base(kElite, fx(-120), fx(-100));
    const auto group = standing_group(s, -60.0f, 60.0f);
    s.step();
    // Two members named, and a queued waypoint after it: each member gets one destination and one
    // queued waypoint, not one per member named.
    s.issue_move_commands({group[0], group[1]}, kElite, fx(80.0f), fx(60.0f), fx(12.0f));
    s.issue_move_commands({group[0], group[3]}, kElite, fx(80.0f), fx(120.0f), fx(12.0f), true);
    s.step();
    for (const EntityId member : group)
        require(s.get_unit_waypoints(member).size() == 2, "each member has the point and the queued waypoint once, has " +
                std::to_string(s.get_unit_waypoints(member).size()));
}

TEST(a_group_still_answers_orders_after_losing_members) {
    Simulation s;
    s.start();
    test_access(s).create_faction_base(kElite, fx(-120), fx(-100));
    const auto group = standing_group(s, -60.0f, 60.0f);
    test_access(s).destroy_unit(group[0]);
    s.step();
    const int count = s.unit_count(kElite);
    require(s.issue_move_commands({group[3]}, kElite, fx(100.0f), fx(60.0f), fx(12.0f)) == 1, "the order is accepted");
    for (int tick = 0; tick < 20 * 20; ++tick) s.step();
    for (size_t index = 1; index < group.size(); ++index)
        require(distance_to(s, group[index], 100.0f, 60.0f) < 40.0f, "the survivors still move together");
    require(s.unit_count(kElite) == count, "the lost member no longer counts");
}

TEST(infantry_counts_every_figure_toward_the_cap) {
    Simulation s;
    s.start();
    test_access(s).create_faction_base(FactionId::MASS_WARFARE, fx(-120), fx(-100));
    s.step();
    const int before = s.unit_count(FactionId::MASS_WARFARE);
    test_access(s).create_unit_with_type(fx(0.0f), fx(60.0f), kRifleCompany, FactionId::MASS_WARFARE);
    s.step();
    require(s.unit_count(FactionId::MASS_WARFARE) == before + 12, "a rifle company of twelve figures counts twelve");
    test_access(s).set_unit_cap_per_player(s.unit_count(FactionId::MASS_WARFARE) + 11);
    require(test_access(s).create_unit_with_type(fx(60.0f), fx(60.0f), kRifleCompany, FactionId::MASS_WARFARE) < 0,
            "a second company does not fit in eleven free slots");
}

TEST(groups_survive_a_save_and_load) {
    Simulation s;
    s.start();
    test_access(s).create_faction_base(kElite, fx(-120), fx(-100));
    const auto group = standing_group(s, -60.0f, 60.0f);
    s.step();
    const auto save = save_to_bytes(s);
    Simulation loaded;
    const std::string problem = load_from_bytes(loaded, save);
    require(problem.empty(), problem);
    require(loaded.full_state_hash() == s.full_state_hash(), "the same state");
    for (const EntityId member : group)
        require(units::group_of(test_access(loaded).component_manager(), member) == group.front(), "each member keeps its group");
    s.issue_move_commands({group[1]}, kElite, fx(100.0f), fx(60.0f), fx(12.0f));
    loaded.issue_move_commands({group[1]}, kElite, fx(100.0f), fx(60.0f), fx(12.0f));
    for (int tick = 0; tick < 20 * 10; ++tick) {
        s.step();
        loaded.step();
    }
    require(loaded.full_state_hash() == s.full_state_hash(), "and the loaded group moves exactly as the original");
}

TEST(a_group_table_out_of_order_or_naming_a_later_unit_is_refused) {
    const auto read = [](std::vector<std::pair<uint32_t, uint32_t>> entries) {
        mow::sim::ByteWriter out;
        out.u32(static_cast<uint32_t>(entries.size()));
        for (const auto& [unit, group] : entries) {
            out.u32(unit);
            out.u32(group);
        }
        mow::sim::ByteReader in(out.data());
        GroupTable table;
        return read_unit_groups(in, table);
    };
    require(read({{3, 3}, {5, 3}, {9, 3}}), "a well-formed table reads");
    require(!read({{5, 3}, {3, 3}}), "units out of order are refused");
    require(!read({{3, 3}, {3, 3}}), "a unit listed twice is refused");
    require(!read({{3, 5}}), "a group named by a later unit is refused");
}

TEST(selecting_one_member_selects_the_players_whole_group_and_nothing_else) {
    Simulation s;
    s.start();
    test_access(s).create_faction_base(kElite, fx(-120), fx(-100));
    const auto group = standing_group(s, -60.0f, 60.0f);
    const auto loner = static_cast<EntityId>(test_access(s).create_unit_with_type(fx(-60.0f), fx(120.0f), kTank, kElite));
    test_access(s).destroy_unit(group[1]);
    s.step();
    const auto picked = s.with_whole_groups({group[3], loner}, kElite);
    require(picked == std::vector<EntityId>({group[0], group[2], group[3], loner}), "the living members and the loner, in id order");
    require(s.with_whole_groups({group[3]}, FactionId::MASS_WARFARE) == std::vector<EntityId>({group[3]}),
            "another side's selection never reveals the group");
}
