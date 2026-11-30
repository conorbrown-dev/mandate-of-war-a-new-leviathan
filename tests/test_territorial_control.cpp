#include "ticks.hpp"
#include "test_framework.hpp"
#include "ecs/components/territorial_control.hpp"
#include "ecs/components/factions.hpp"
#include "simulation/simulation.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

namespace {
// Whole metres and eighths of a metre, which every number in these tests is.
constexpr mow::sim::Fixed metres(int whole) { return mow::sim::Fixed::from_int(whole); }
constexpr mow::sim::Fixed eighths(int count) { return mow::sim::Fixed::from_raw(count * (mow::sim::Fixed::kOneRaw / 8)); }
}  // namespace

TEST(territorial_control_state_transitions) {
    using namespace rts;
    
    TerritorialControlState state = TerritorialControlState::NEUTRAL;
    
    if (state != TerritorialControlState::NEUTRAL) {
        throw std::runtime_error("Initial state should be NEUTRAL");
    }
    
    state = TerritorialControlState::CLAIMED;
    
    if (state != TerritorialControlState::CLAIMED) {
        throw std::runtime_error("State should transition to CLAIMED");
    }
    
    state = TerritorialControlState::SECURED;
    
    if (state != TerritorialControlState::SECURED) {
        throw std::runtime_error("State should transition to SECURED");
    }
    
    state = TerritorialControlState::CONSOLIDATED;
    
    if (state != TerritorialControlState::CONSOLIDATED) {
        throw std::runtime_error("State should transition to CONSOLIDATED");
    }
    
    state = TerritorialControlState::ESTABLISHED;
    
    if (state != TerritorialControlState::ESTABLISHED) {
        throw std::runtime_error("State should transition to ESTABLISHED");
    }
}

TEST(zone_type_progression) {
    using namespace rts;
    
    ZoneType zone = ZoneType::RECONZONE;
    
    if (zone != ZoneType::RECONZONE) {
        throw std::runtime_error("Initial zone should be RECONZONE");
    }
    
    zone = ZoneType::HELIPADZONE;
    
    if (zone != ZoneType::HELIPADZONE) {
        throw std::runtime_error("Zone should transition to HELIPADZONE");
    }
    
    zone = ZoneType::SECUREZONE;
    
    if (zone != ZoneType::SECUREZONE) {
        throw std::runtime_error("Zone should transition to SECUREZONE");
    }
    
    zone = ZoneType::CONSOLIDATIONZONE;
    
    if (zone != ZoneType::CONSOLIDATIONZONE) {
        throw std::runtime_error("Zone should transition to CONSOLIDATIONZONE");
    }
    
    zone = ZoneType::ESTABLISHMENTZONE;
    
    if (zone != ZoneType::ESTABLISHMENTZONE) {
        throw std::runtime_error("Zone should transition to ESTABLISHMENTZONE");
    }
    
    zone = ZoneType::FOBZONE;
    
    if (zone != ZoneType::FOBZONE) {
        throw std::runtime_error("Zone should transition to FOBZONE");
    }
    
    zone = ZoneType::LOGISTICSZONE;
    
    if (zone != ZoneType::LOGISTICSZONE) {
        throw std::runtime_error("Zone should transition to LOGISTICSZONE");
    }
    
    zone = ZoneType::HELIPADZONE;
    
    if (zone != ZoneType::HELIPADZONE) {
        throw std::runtime_error("Zone should transition to HELIPADZONE");
    }
}

TEST(seizure_capability_flags) {
    using namespace rts;
    
    if (static_cast<int>(SeizureCapability::RECON) < 0) {
        throw std::runtime_error("RECON capability flag should be non-negative");
    }
    
    if (static_cast<int>(SeizureCapability::SEIZURE) < 0) {
        throw std::runtime_error("SEIZURE capability flag should be non-negative");
    }
    
    if (static_cast<int>(SeizureCapability::SECURE) < 0) {
        throw std::runtime_error("SECURE capability flag should be non-negative");
    }
    
    if (static_cast<int>(SeizureCapability::CONSTRUCT_FOB) < 0) {
        throw std::runtime_error("CONSTRUCT_FOB capability flag should be non-negative");
    }
    
    if (static_cast<int>(SeizureCapability::CONSTRUCT_LOGISTICS) < 0) {
        throw std::runtime_error("CONSTRUCT_LOGISTICS capability flag should be non-negative");
    }
    
    if (static_cast<int>(SeizureCapability::ESTABLISH_BASE) < 0) {
        throw std::runtime_error("ESTABLISH_BASE capability flag should be non-negative");
    }
    
    if (static_cast<int>(SeizureCapability::DEFEND) < 0) {
        throw std::runtime_error("DEFEND capability flag should be non-negative");
    }
    
    if (static_cast<int>(SeizureCapability::HARVEST_SECURED) < 0) {
        throw std::runtime_error("HARVEST_SECURED capability flag should be non-negative");
    }
}

TEST(installation_type_definitions) {
    using namespace rts;
    
    if (static_cast<int>(InstallationType::COMMAND_POST) < 0) {
        throw std::runtime_error("COMMAND_POST should be non-negative");
    }
    
    if (static_cast<int>(InstallationType::FORWARD_OPERATING_BASE) < 0) {
        throw std::runtime_error("FOB should be non-negative");
    }
    
    if (static_cast<int>(InstallationType::LOGISTICS_HUB) < 0) {
        throw std::runtime_error("LOGISTICS_HUB should be non-negative");
    }
    
    if (static_cast<int>(InstallationType::RECON_STATION) < 0) {
        throw std::runtime_error("RECON_STATION should be non-negative");
    }
    
    if (static_cast<int>(InstallationType::DEFENSIVE_BATTERY) < 0) {
        throw std::runtime_error("DEFENSIVE_BATTERY should be non-negative");
    }
    
    if (static_cast<int>(InstallationType::AIRFIELD) < 0) {
        throw std::runtime_error("AIRFIELD should be non-negative");
    }
    
    if (static_cast<int>(InstallationType::NAVAL_BASE) < 0) {
        throw std::runtime_error("NAVAL_BASE should be non-negative");
    }
}

TEST(zone_progression_methods) {
    using namespace rts;
    
    TerritorialControlManager manager;
    
    // Add test zones
    manager.assign_zone(metres(0), metres(0), metres(50), ZoneType::RECONZONE, FactionId::ELITE_PRECISION);
    
    bool can_progress = manager.can_progress_to(ZoneType::RECONZONE, ZoneType::SEIZUREZONE);
    if (!can_progress) {
        throw std::runtime_error("Should be able to progress from RECONZONE to SEIZUREZONE");
    }
    
    can_progress = manager.can_progress_to(ZoneType::RECONZONE, ZoneType::SECUREZONE);
    if (can_progress) {
        throw std::runtime_error("Should not be able to skip SEIZUREZONE");
    }
    
    can_progress = manager.can_progress_to(ZoneType::SEIZUREZONE, ZoneType::RECONZONE);
    if (can_progress) {
        throw std::runtime_error("Should not be able to regress to earlier zone");
    }
    
    Amount rate = manager.calculate_progress_rate(ZoneType::RECONZONE, FactionId::ELITE_PRECISION);
    if (rate != Amount::from_ratio(15, 10)) {
        throw std::runtime_error("Progress rate should be positive");
    }
    
    rate = manager.calculate_progress_rate(ZoneType::SEIZUREZONE, FactionId::MASS_WARFARE);
    if (rate != Amount::from_ratio(8, 10)) {
        throw std::runtime_error("Progress rate should be positive");
    }
    
    rate = manager.calculate_progress_rate(ZoneType::ESTABLISHMENTZONE, FactionId::INDUSTRIAL_EXPERIMENTAL);
    if (rate != Amount::from_ratio(5, 10)) {
        throw std::runtime_error("Progress rate should be positive");
    }
}

TEST(unit_capabilities_are_assigned_from_prototypes) {
    using namespace rts;

    const auto& prototypes = get_unit_prototypes();
    const auto engineer_prototype = prototypes.find(UnitType::INDUSTRIAL_ENGINEERING);
    if (engineer_prototype == prototypes.end() || engineer_prototype->second.capabilities.size() != 8) {
        throw std::runtime_error("Industrial engineering capabilities should be authored in content");
    }

    Simulation simulation;
    simulation.start();
    const Entity combat_unit{
        static_cast<EntityId>(test_access(simulation).create_unit_with_type(
            fx(0.0f), fx(0.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION))};
    const Entity engineer{
        static_cast<EntityId>(test_access(simulation).create_unit_with_type(
            fx(10.0f), fx(0.0f), UnitType::INDUSTRIAL_ENGINEERING,
            FactionId::INDUSTRIAL_EXPERIMENTAL))};

    if (!has_capability(test_access(simulation).component_manager(), combat_unit.id, SeizureCapability::SEIZURE) ||
        !has_capability(test_access(simulation).component_manager(), combat_unit.id, SeizureCapability::DEFEND)) {
        throw std::runtime_error("combat prototype should receive combat territorial capabilities");
    }
    if (has_capability(test_access(simulation).component_manager(), combat_unit.id, SeizureCapability::CONSTRUCT_FOB)) {
        throw std::runtime_error("combat prototype should not construct FOBs");
    }
    if (!has_capability(test_access(simulation).component_manager(), engineer.id, SeizureCapability::CONSTRUCT_FOB) ||
        !has_capability(test_access(simulation).component_manager(), engineer.id, SeizureCapability::CONSTRUCT_LOGISTICS) ||
        !has_capability(test_access(simulation).component_manager(), engineer.id, SeizureCapability::HARVEST_SECURED)) {
        throw std::runtime_error("Industrial engineering prototype should receive construction capabilities");
    }
}

TEST(fob_construction_progress_completes_deterministically) {
    using namespace rts;

    TerritorialControlManager manager;
    manager.add_installation(metres(20), metres(30), InstallationType::FORWARD_OPERATING_BASE,
                              FactionId::INDUSTRIAL_EXPERIMENTAL);

    const auto initial = manager.get_installation_at(metres(20), metres(30));
    if (initial.active || !initial.constructing || initial.construction_progress != mow::sim::Fixed::zero() ||
        initial.construction_cost != Amount::from_int(500)) {
        throw std::runtime_error("FOB should start as a paid, inactive construction");
    }

    for_ms(5000, [&] { manager.update(); });
    const auto halfway = manager.get_installation_at(metres(20), metres(30));
    if (halfway.active || !halfway.constructing ||
        halfway.construction_progress != mow::sim::Fixed::from_ratio(1, 2)) {
        throw std::runtime_error("FOB should report deterministic halfway progress");
    }

    // Assembly takes one tick more than the nominal ten seconds, as the old float sum of 0.005 a
    // tick did (forward_base_ready_ticks()). (This test used to pass two 5-second steps, which hid that.)
    for_ms(5000, [&] { manager.update(); });
    const auto nearly = manager.get_installation_at(metres(20), metres(30));
    if (nearly.active || !nearly.constructing ||
        nearly.construction_progress != mow::sim::Fixed::from_raw(mow::sim::Fixed::kOneRaw - 1)) {
        throw std::runtime_error("FOB should still be a hair short after 200 ticks");
    }
    manager.update();
    const auto complete = manager.get_installation_at(metres(20), metres(30));
    if (!complete.active || complete.constructing || complete.construction_progress != mow::sim::Fixed::one()) {
        throw std::runtime_error("FOB should become active exactly at completion");
    }
}

TEST(fob_install_command_requires_construction_capability) {
    using namespace rts;

    Simulation simulation;
    simulation.start();
    const auto combat = static_cast<EntityId>(test_access(simulation).create_unit_with_type(
        fx(0.0f), fx(0.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION));
    const auto engineer = static_cast<EntityId>(test_access(simulation).create_unit_with_type(
        fx(5.0f), fx(0.0f), UnitType::INDUSTRIAL_ENGINEERING, FactionId::INDUSTRIAL_EXPERIMENTAL));

    if (simulation.issue_install_commands({combat}, FactionId::ELITE_PRECISION, fx(20.0f), fx(30.0f),
                                           InstallationType::FORWARD_OPERATING_BASE) != 0) {
        throw std::runtime_error("combat unit without CONSTRUCT_FOB must be rejected");
    }
    if (simulation.issue_install_commands({engineer}, FactionId::INDUSTRIAL_EXPERIMENTAL, fx(20.0f), fx(30.0f),
                                           InstallationType::FORWARD_OPERATING_BASE) != 1) {
        throw std::runtime_error("engineering unit with CONSTRUCT_FOB should be accepted");
    }
}

// Pins when a forward operating base ordered in play becomes usable: 10 s nominal, one tick late
// (the old float progress sum fell just short on tick 200).
TEST(fob_ordered_in_play_is_usable_on_the_201st_tick_of_construction) {
    using namespace rts;

    Simulation simulation;
    simulation.start();
    test_access(simulation).initialize_faction(FactionId::INDUSTRIAL_EXPERIMENTAL, fx(0.0f), fx(0.0f));
    const auto engineer = static_cast<EntityId>(test_access(simulation).create_unit_with_type(
        fx(5.0f), fx(0.0f), UnitType::INDUSTRIAL_ENGINEERING, FactionId::INDUSTRIAL_EXPERIMENTAL));
    if (simulation.issue_install_commands({engineer}, FactionId::INDUSTRIAL_EXPERIMENTAL, fx(20.0f), fx(30.0f),
                                          InstallationType::FORWARD_OPERATING_BASE) != 1) {
        throw std::runtime_error("the install order should be accepted");
    }
    const auto active = [&] {
        return test_access(simulation).territorial_control_manager().has_active_installation(
            FactionId::INDUSTRIAL_EXPERIMENTAL, InstallationType::FORWARD_OPERATING_BASE);
    };
    int ticks = 0;
    while (!active() && ticks < 400) {
        simulation.step();
        ++ticks;
    }
    if (ticks != 201) throw std::runtime_error("FOB usable after " + std::to_string(ticks) + " steps");
}

// The edges of the installation queries: how far counts as "at" an installation, and which of two
// equally near ones a "nearest" question names (the one added later).
TEST(installation_query_boundaries_and_ties) {
    using namespace rts;
    const auto require = [](bool ok, const char* what) {
        if (!ok) throw std::runtime_error(what);
    };
    const FactionId side = FactionId::ELITE_PRECISION;
    TerritorialControlManager manager;
    manager.add_installation(metres(-300), metres(400), InstallationType::AIRFIELD, side);
    manager.add_installation(metres(300), metres(-400), InstallationType::AIRFIELD, side);   // as near the middle

    mow::sim::Fixed x, y;
    require(manager.get_active_installation_position_near(side, InstallationType::AIRFIELD, metres(0), metres(0), metres(500), x, y) &&
            x == metres(300) && y == metres(-400), "of two equally near, the later one, and the limit itself counts");
    require(!manager.get_active_installation_position_near(side, InstallationType::AIRFIELD, metres(0), metres(0), eighths(499 * 8 + 4), x, y),
            "beyond the limit there is none");
    require(!manager.get_active_installation_position_near(side, InstallationType::AIRFIELD, metres(0), metres(0), metres(-1), x, y),
            "a negative limit finds nothing");
    require(manager.get_active_installation_position_near(side, InstallationType::AIRFIELD, metres(-250), metres(400), std::nullopt, x, y) &&
            x == metres(-300) && y == metres(400), "with no limit, the nearer one");
    require(manager.get_active_installation_position(side, InstallationType::AIRFIELD, x, y) && x == metres(-300) && y == metres(400),
            "without a place, the first one added");

    require(manager.get_installation_at(metres(-300), eighths(401 * 8 + 4)).active, "1.5 m away is at it");
    require(!manager.get_installation_at(metres(-300), eighths(401 * 8 + 5)).active, "further is not");

    manager.remove_installation(metres(-300), metres(401), InstallationType::AIRFIELD);
    require(manager.active_installation_count(side, InstallationType::AIRFIELD) == 2, "removing needs less than 1 m");
    manager.remove_installation(metres(-300), eighths(400 * 8 + 7), InstallationType::AIRFIELD);
    require(manager.active_installation_count(side, InstallationType::AIRFIELD) == 1, "within 1 m it goes");
}
