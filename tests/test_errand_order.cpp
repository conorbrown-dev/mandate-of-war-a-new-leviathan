// Errands (taking a fuel depot, a Materials site or a power station) are acted on in the order they
// were GIVEN, not by entity id. When two units of two sides arrive on one tick, each changes the
// holder as its turn comes, so the one ordered last holds it. Each case is run both ways round:
// going by entity id instead would get one of the two wrong.
#include <stdexcept>
#include <string>

#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

constexpr FactionId kWest = FactionId::ELITE_PRECISION;
constexpr FactionId kEast = FactionId::MASS_WARFARE;
constexpr float kSiteX = 500.0f;

// Two engineers, two metres either side of one place. `first` has the lower entity id.
struct Pair {
    Simulation simulation;
    EntityId west = INVALID_ENTITY;
    EntityId east = INVALID_ENTITY;
    EntityId west_base = INVALID_ENTITY;
    EntityId east_base = INVALID_ENTITY;

    Pair() {
        test_access(simulation).configure_world_size(fx(40000.0f), fx(40000.0f));
        simulation.start();
        test_access(simulation).enable_ai(false);
        west_base = test_access(simulation).create_faction_base(kWest, fx(-4000.0f), fx(0.0f));
        east_base = test_access(simulation).create_faction_base(kEast, fx(4000.0f), fx(0.0f));
        west = unit(kSiteX - 2.0f, kWest);
        east = unit(kSiteX + 2.0f, kEast);
        check(west < east, "the western unit has the lower id");
    }
    ~Pair() { simulation.stop(); }

    EntityId unit(float x, FactionId side) {
        const int id = test_access(simulation).create_unit_with_type(fx(x), fx(0.0f), UnitType::INDUSTRIAL_ENGINEERING, side);
        check(id >= 0, "a unit");
        return static_cast<EntityId>(id);
    }
};

void add_node(Pair& pair, EntityId id, ResourceNode::Type type) {
    test_access(pair.simulation).production_manager().add_resource_node(id,
        ResourceNode{fx(kSiteX), fx(0.0f), Amount::from_int(1500), Amount::from_int(1500), type, false});
}

// Gives both errands before one tick, in the order asked, runs it, and says who holds the place.
template <typename Order, typename Holder>
int holder_after(Pair& pair, bool west_ordered_first, Order order, Holder holder) {
    const EntityId first = west_ordered_first ? pair.west : pair.east;
    const EntityId second = west_ordered_first ? pair.east : pair.west;
    check(order(first, first == pair.west ? kWest : kEast), "the first errand is accepted");
    check(order(second, second == pair.west ? kWest : kEast), "the second errand is accepted");
    pair.simulation.step();
    return holder();
}
}  // namespace

TEST(two_units_taking_a_fuel_depot_on_one_tick_act_in_the_order_they_were_sent) {
    for (const bool west_first : {true, false}) {
        Pair pair;
        add_node(pair, 910, ResourceNode::Type::ENERGY);
        const int holder = holder_after(pair, west_first,
            [&](EntityId unit, FactionId side) {
                return pair.simulation.issue_harvest_commands({unit}, side, fx(kSiteX), fx(0.0f)) == 1;
            },
            [&] { return pair.simulation.fuel_depots().at(0).owner; });
        check(holder == static_cast<int>(west_first ? kEast : kWest), "the side sent last holds the depot");
    }
}

TEST(two_units_taking_a_materials_site_on_one_tick_act_in_the_order_they_were_sent) {
    for (const bool west_first : {true, false}) {
        Pair pair;
        add_node(pair, 920, ResourceNode::Type::METAL);
        const int holder = holder_after(pair, west_first,
            [&](EntityId unit, FactionId side) {
                return pair.simulation.issue_harvest_commands({unit}, side, fx(kSiteX), fx(0.0f)) == 1;
            },
            [&] { return pair.simulation.material_sites().at(0).owner; });
        check(holder == static_cast<int>(west_first ? kEast : kWest), "the side sent last holds the site");
    }
}

TEST(two_units_taking_a_power_station_on_one_tick_act_in_the_order_they_were_sent) {
    for (const bool west_first : {true, false}) {
        Pair pair;
        PowerGrid& grid = test_access(pair.simulation).power_grid();
        check(grid.add_node({1, PowerNodeKind::STATION, fx(kSiteX), fx(0.0f), -1, Amount::from_int(120), Amount::zero()}),
              "a station");
        const int holder = holder_after(pair, west_first,
            [&](EntityId unit, FactionId side) {
                return pair.simulation.issue_power_command(unit, side, Simulation::PowerOrder::CAPTURE_STATION, 1) == 1;
            },
            [&] { return test_access(pair.simulation).power_grid().node(1)->owner; });
        check(holder == static_cast<int>(west_first ? kEast : kWest), "the side sent last holds the station");
    }
}
