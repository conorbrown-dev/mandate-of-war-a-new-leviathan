#include "test_framework.hpp"
#include "map/heightfield_file.hpp"
#include "simulation/terrain.hpp"
#include "data/parsed_numbers.hpp"
#include "simulation/simulation.hpp"
#include <fstream>
#include <limits>
#include "mow/sim/bytes.hpp"
#include "fx.hpp"

using namespace rts;
namespace {
int checks=0;
void verify(bool condition,const char* reason) { ++checks; if(!condition) throw std::runtime_error(reason); }
// The height at a place given in metres, as a number the checks can compare.
float height_of(const Terrain& terrain, float x, float y) { return fl(terrain.height_at(fx(x), fx(y))); }
}

TEST(terrain_load_heightfield_file) {
    std::vector<float> test_data(320 * 320);
    for (size_t i = 0; i < test_data.size(); ++i) {
        test_data[i] = static_cast<float>(i);
    }
    
    std::string path = temp_file("test_heightmap.json");
    write_heightfield(path, 320, 320, test_data);
    
    Terrain terrain;
    terrain.load_from_file(path);
    
    verify(terrain.data().size() == 320 * 320, "terrain data size matches grid");
    for (int y = 0; y < 320; ++y) {
        for (int x = 0; x < 320; ++x) {
            verify(std::abs(fl(terrain.data()[y * 320 + x]) - static_cast<float>(y * 320 + x)) < 0.01f, 
                   "terrain height value matches test data");
        }
    }
    std::cout << "terrain_load_binary_heightmap checks=" << checks << '\n';
}

TEST(terrain_height_at_coordinates) {
    std::vector<float> test_data(320 * 320);
    for (int y = 0; y < 320; ++y) {
        for (int x = 0; x < 320; ++x) {
            test_data[y * 320 + x] = static_cast<float>(y * 320 + x);
        }
    }
    
    std::string path = temp_file("test_heightmap.json");
    write_heightfield(path, 320, 320, test_data);
    
    Terrain terrain;
    terrain.load_from_file(path);
    
    // The 320 samples include both world edges, matching Godot's terrain mesh.
    verify(std::abs(height_of(terrain, -160.0f, -160.0f) - 0.0f) < 0.001f, "height at corner (-160,-160)");
    verify(std::abs(height_of(terrain, 0.0f, 0.0f) - 51199.5f) < 0.001f, "height at center interpolates the rendered triangle");
    verify(std::abs(height_of(terrain, 160.0f, 160.0f) - 102399.0f) < 0.001f, "height at corner (160,160)");
    std::cout << "terrain_height_at_coordinates checks=" << checks << '\n';
}

TEST(terrain_out_of_bounds_returns_zero) {
    std::vector<float> test_data(320 * 320, 50.0f);
    std::string path = temp_file("test_heightmap.json");
    write_heightfield(path, 320, 320, test_data);
    
    Terrain terrain;
    terrain.load_from_file(path);
    
    verify(std::abs(height_of(terrain, -200.0f, 0.0f)) < 0.001f, "out-of-bounds west");
    verify(std::abs(height_of(terrain, 200.0f, 0.0f)) < 0.001f, "out-of-bounds east");
    verify(std::abs(height_of(terrain, 0.0f, -200.0f)) < 0.001f, "out-of-bounds north");
    verify(std::abs(height_of(terrain, 0.0f, 200.0f)) < 0.001f, "out-of-bounds south");
    std::cout << "terrain_out_of_bounds_returns_zero checks=" << checks << '\n';
}

TEST(terrain_ground_units_follow_heightfield) {
    std::vector<float> test_data(320 * 320, 12.0f);
    const std::string path = temp_file("test_heightmap_ground_units.json");
    write_heightfield(path, 320, 320, test_data);

    Simulation simulation;
    simulation.start();
    simulation.terrain().load_from_file(path);
    simulation.terrain().set_world_bounds(fx(320.0f), fx(320.0f));
    const auto entity = simulation.create_unit_with_type(fx(-100.0f), fx(-100.0f),
        UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION);
    verify(entity > 0, "ground unit created for heightfield collision test");
    auto* position = simulation.component_manager().get_component<Position>(static_cast<EntityId>(entity));
    verify(position && std::abs(fl(position->z) - 12.0f) < 0.001f, "ground unit spawns at terrain height");
    simulation.move_unit(static_cast<EntityId>(entity), fx(-90.0f), fx(-90.0f));
    simulation.step();
    position = simulation.component_manager().get_component<Position>(static_cast<EntityId>(entity));
    verify(position && std::abs(fl(position->z) - 12.0f) < 0.001f, "ground unit retains terrain height after movement");
}

TEST(terrain_flatten_rect_levels_touching_points_only) {
    const std::string path = temp_file("flatten_terrain.json");
    std::vector<float> data(320 * 320, 0.0f);
    for (int row = 0; row < 320; ++row) {
        for (int column = 0; column < 320; ++column) {
            data[row * 320 + column] = static_cast<float>(column) * 10.0f;
        }
    }
    write_heightfield(path, 320, 320, data);
    Terrain terrain;
    terrain.set_world_bounds(fx(40000.0f), fx(40000.0f));
    terrain.load_from_file(path);

    const uint32_t before = terrain.revision();
    verify(terrain.flatten_rect(fx(0.0f), fx(0.0f), fx(30.0f), fx(30.0f), fx(500.0f)), "loaded terrain can be levelled");
    verify(terrain.revision() == before + 1, "levelling advances the terrain revision");
    for (float x : {-30.0f, 0.0f, 30.0f}) {
        for (float y : {-30.0f, 0.0f, 30.0f}) {
            verify(std::abs(height_of(terrain, x, y) - 500.0f) < 0.01f, "levelled footprint is flat");
        }
    }
    verify(height_of(terrain, 4000.0f, 0.0f) > 1900.0f, "ground away from the site keeps its height");
}

namespace {
// Rises east at 0.2, then 0.55, then 2.0: direct, earthworks and cliff ground.
std::string write_stepped_terrain() {
    const std::string path = temp_file("earthworks_terrain.json");
    std::vector<float> data(320 * 320, 0.0f);
    constexpr float spacing = 40000.0f / 319.0f;
    for (int row = 0; row < 320; ++row) {
        float height = 100.0f;
        for (int column = 0; column < 320; ++column) {
            data[row * 320 + column] = height;
            height += spacing * (column < 110 ? 0.2f : column < 210 ? 0.55f : 2.0f);
        }
    }
    write_heightfield(path, 320, 320, data);
    return path;
}
}

TEST(structure_sites_sort_ground_into_direct_earthworks_and_refused) {
    const std::string path = write_stepped_terrain();
    Simulation simulation;
    simulation.start();
    simulation.configure_world_size(fx(40000.0f), fx(40000.0f));
    simulation.terrain().load_from_file(path);

    const auto direct = simulation.assess_structure_site(0, fx(-12000.0f), fx(0.0f));
    verify(direct.buildable && !direct.earthworks, "gentle ground takes a structure directly");
    const auto graded = simulation.assess_structure_site(0, fx(0.0f), fx(0.0f));
    verify(graded.buildable && graded.earthworks && graded.material > Amount::zero() && graded.fuel > Amount::zero() &&
           graded.seconds > legacy::Single(),
        "steep ground needs earthworks paid in Materials and fuel");
    const auto cliff = simulation.assess_structure_site(0, fx(12000.0f), fx(0.0f));
    verify(!cliff.buildable, "a cliff stays unbuildable");
    simulation.stop();
}

TEST(structure_orders_reserve_direct_ground_before_construction) {
    Simulation simulation;
    simulation.start();
    simulation.configure_world_size(fx(40000.0f), fx(40000.0f));
    const EntityId line = simulation.create_faction_base(FactionId::ELITE_PRECISION, fx(-12000.0f), fx(0.0f));
    verify(line != INVALID_ENTITY, "construction line exists");
    auto* funds = simulation.production_manager().tactical_resources(line);
    verify(funds != nullptr, "construction resources exist");
    funds->materials.current = Amount::from_int(5000);
    verify(simulation.validate_structure_placement(0, fx(0.0f), fx(0.0f)), "flat site starts clear");
    verify(simulation.queue_structure(line, FactionId::ELITE_PRECISION, 0, fx(0.0f), fx(0.0f)), "first direct order is accepted");
    const auto queue_size = simulation.production_manager().production_lines().at(line).queue.size();
    const Amount materials = funds->materials.current;
    verify(!simulation.validate_structure_placement(0, fx(0.0f), fx(0.0f)), "ghost rejects reserved direct site");
    verify(simulation.structure_site_claimed(0, fx(0.0f), fx(0.0f)), "placement reports a reserved native footprint");
    verify(!simulation.validate_structure_placement(1, fx(10.0f), fx(0.0f)), "different structure rejects partial overlap");
    verify(!simulation.queue_structure(line, FactionId::ELITE_PRECISION, 1, fx(10.0f), fx(0.0f)), "overlapping order is refused");
    verify(simulation.production_manager().production_lines().at(line).queue.size() == queue_size &&
        funds->materials.current == materials, "refusal leaves queue and Materials unchanged");
    verify(simulation.validate_structure_placement(0, fx(300.0f), fx(0.0f)), "distant site remains available");
    verify(!simulation.structure_site_claimed(0, fx(300.0f), fx(0.0f)), "distant site is not claimed");
}

TEST(command_post_footprint_refuses_overlapping_construction) {
    Simulation simulation;
    simulation.start();
    simulation.configure_world_size(fx(40000.0f), fx(40000.0f));
    const EntityId line = simulation.create_faction_base(FactionId::ELITE_PRECISION, fx(0.0f), fx(0.0f));
    verify(line != INVALID_ENTITY, "command post exists");
    auto* funds = simulation.production_manager().tactical_resources(line);
    verify(funds != nullptr, "command post has construction resources");
    funds->materials.current = Amount::from_int(5000);
    const Amount materials = funds->materials.current;
    verify(simulation.structure_site_claimed(0, fx(0.0f), fx(0.0f)), "post centre is claimed");
    verify(!simulation.validate_structure_placement(0, fx(0.0f), fx(0.0f)), "outpost ghost rejects the post");
    verify(!simulation.validate_structure_placement(2, fx(100.0f), fx(0.0f)), "airfield ghost rejects partial post overlap");
    verify(!simulation.queue_structure(line, FactionId::ELITE_PRECISION, 2, fx(100.0f), fx(0.0f)),
        "native airfield order cannot cover the command post");
    verify(funds->materials.current == materials &&
        simulation.production_manager().production_lines().at(line).queue.empty(),
        "rejected post overlap leaves resources and queue unchanged");
    verify(simulation.validate_structure_placement(0, fx(200.0f), fx(0.0f)), "clear ground beside post remains buildable");
}

TEST(earthworks_flatten_the_terrain_and_spend_materials_and_fuel) {
    const std::string path = write_stepped_terrain();
    Simulation simulation;
    simulation.start();
    simulation.configure_world_size(fx(40000.0f), fx(40000.0f));
    simulation.terrain().load_from_file(path);
    const EntityId line = simulation.create_faction_base(FactionId::ELITE_PRECISION, fx(-12000.0f), fx(0.0f));
    verify(line != INVALID_ENTITY, "faction base exists");
    auto* funds = simulation.production_manager().tactical_resources(line);
    verify(funds != nullptr, "faction has resources");
    funds->materials.current = Amount::from_int(5000);
    funds->fuel.current = Amount::from_int(5000);

    const auto site = simulation.assess_structure_site(0, fx(0.0f), fx(0.0f));
    verify(site.earthworks, "fixture site needs earthworks");
    const float low_edge = height_of(simulation.terrain(), -30.0f, 0.0f);
    const float high_edge = height_of(simulation.terrain(), 30.0f, 0.0f);
    verify(high_edge - low_edge > 10.0f, "fixture site starts sloped");

    funds->fuel.current = site.fuel - Amount::one();
    verify(!simulation.queue_structure(line, FactionId::ELITE_PRECISION, 0, fx(0.0f), fx(0.0f)), "earthworks need enough fuel");
    funds->fuel.current = Amount::from_int(5000);
    verify(simulation.queue_structure(line, FactionId::ELITE_PRECISION, 0, fx(0.0f), fx(0.0f)), "structure is accepted");
    const auto queue_size = simulation.production_manager().production_lines().at(line).queue.size();
    verify(!simulation.validate_structure_placement(0, fx(0.0f), fx(0.0f)), "claimed earthworks site is unavailable immediately");
    verify(!simulation.queue_structure(line, FactionId::ELITE_PRECISION, 0, fx(0.0f), fx(0.0f)), "duplicate structure order is refused");
    verify(simulation.production_manager().production_lines().at(line).queue.size() == queue_size,
        "refused overlapping order does not add a construction job");
    const auto& queue = simulation.production_manager().production_lines().at(line).queue;
    verify(queue.size() == 2 && queue.front().structure_type == EARTHWORKS_JOB, "earthworks run before the structure");

    const uint32_t revision = simulation.terrain().revision();
    const int ticks = static_cast<int>((site.seconds * legacy::Single::from_int(20)).to_fixed().floor_int()) + 5;
    for (int tick = 0; tick < ticks; ++tick) simulation.step();
    funds = simulation.production_manager().tactical_resources(line);
    verify(simulation.terrain().revision() == revision + 1, "earthworks change the terrain once");
    const float level = height_of(simulation.terrain(), -30.0f, 0.0f);
    verify(std::abs(level - height_of(simulation.terrain(), 30.0f, 0.0f)) < 0.01f, "the site is level");
    verify(level > low_edge && level < high_edge, "the level sits between the old edges");
    verify(funds->fuel.current == Amount::from_int(5000) - site.fuel, "earthworks spend their fuel");
    // All of the earthworks' price, plus the few ticks of the structure that started after them.
    const Amount after_earthworks = Amount::from_int(5000) - site.material;
    verify(funds->materials.current <= after_earthworks && funds->materials.current >= after_earthworks - Amount::from_int(5),
        "earthworks spend their Materials");
    verify(!simulation.assess_structure_site(0, fx(40.0f), fx(0.0f)).earthworks, "levelled ground needs no more earthworks beside it");

    const auto ground = simulation.create_unit_with_type(fx(0.0f), fx(20.0f), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION);
    verify(ground > 0, "unit fixture is created on the pad");
    const auto* position = simulation.component_manager().get_component<Position>(static_cast<EntityId>(ground));
    verify(position && std::abs(fl(position->z) - level) < 0.01f, "units stand on the flattened ground");
    simulation.stop();
}

TEST(terrain_height_scale_keeps_slopes_at_every_map_size) {
    // The authored 40 km theater, redrawn at each supported size with heights
    // scaled by the same factor, must keep every slope and the same shape.
    const float reference = 40000.0f;
    Terrain authored;
    authored.set_world_bounds(fx(reference), fx(reference));
    authored.load_from_file("godot/project/scenarios/terrain.json");
    for (const float size : {5000.0f, 10000.0f, 20000.0f, 40000.0f, 80000.0f}) {
        const float scale = size / reference;
        Terrain scaled;
        scaled.set_world_bounds(fx(size), fx(size));
        scaled.load_from_file("godot/project/scenarios/terrain.json", fx(scale));
        verify(scaled.data().size() == authored.data().size(), "scaled terrain keeps its grid");
        for (const float fx : {-0.4f, -0.1f, 0.0f, 0.23f, 0.45f}) {
            for (const float fy : {-0.45f, -0.2f, 0.0f, 0.3f, 0.41f}) {
                const float expected = height_of(authored, fx * reference, fy * reference) * scale;
                verify(std::abs(height_of(scaled, fx * size, fy * size) - expected) < 0.01f + std::abs(expected) * 1e-4f,
                       "the same relative point has a proportionally scaled height");
            }
        }
    }
    bool rejected = false;
    try { Terrain bad; bad.load_from_file("godot/project/scenarios/terrain.json", Fixed::zero()); } catch (const std::exception&) { rejected = true; }
    verify(rejected, "a zero height scale is refused");
}

TEST(a_data_figure_converts_to_fixed_the_same_way_on_every_machine) {
    using data::fixed_through_single;
    verify(fixed_through_single(0.0).raw() == 0 && fixed_through_single(1.0).raw() == 65536 &&
               fixed_through_single(-1.0).raw() == -65536, "whole numbers");
    verify(fixed_through_single(0.5).raw() == 32768 && fixed_through_single(-0.25).raw() == -16384,
           "binary fractions are exact");
    // 1/131072 is exactly half a raw step: halves round away from zero, both ways.
    verify(fixed_through_single(1.0 / 131072.0).raw() == 1 && fixed_through_single(-1.0 / 131072.0).raw() == -1,
           "halves round away from zero");
    verify(fixed_through_single(1.0 / 262144.0).raw() == 0, "a quarter step rounds to nothing");
    // Through single precision first: 1000.1 is 1000.09997558... there, 1 raw step under the decimal.
    verify(fixed_through_single(1000.1).raw() == 65542552 && static_cast<std::int64_t>(1000.1 * 65536.0 + 0.5) == 65542554,
           "single precision decides the last place");
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double infinity = std::numeric_limits<double>::infinity();
    verify(fixed_through_single(nan).raw() == 0, "NaN is zero");
    verify(fixed_through_single(infinity) == Fixed::max(), "infinity saturates");
    verify(fixed_through_single(-infinity) == Fixed::min(), "negative infinity saturates");
    verify(fixed_through_single(1.0e30) == Fixed::max() && fixed_through_single(-1.0e30) == Fixed::min(),
           "huge values saturate");
    for (const float value : {0.0f, 1.0f, -3.5f, 12345.0f, 0.015625f, -20000.0f}) {
        verify(fl(fixed_through_single(value)) == value, "values on the 1/65536 grid survive a round trip");
    }
    verify(data::finite_as_single(1.0) && !data::finite_as_single(infinity) && !data::finite_as_single(nan) &&
               !data::finite_as_single(1.0e300), "a figure single precision cannot hold is not a number there");
}

TEST(a_data_figure_converts_to_an_amount_and_an_angle_without_losing_its_place) {
    verify(data::amount_from_data(77.6).raw() == 77600000, "an amount never passes through single precision");
    verify(data::amount_from_data(0.0000005).raw() == 1 && data::amount_from_data(-0.0000005).raw() == -1,
           "halves go away from zero");
    verify(data::amount_from_data(std::numeric_limits<double>::quiet_NaN()) == Amount::zero() &&
               data::amount_from_data(1.0e300) == Amount::max() && data::amount_from_data(-1.0e300) == Amount::min(),
           "NaN is zero and the ends stop");
    // A test's own radians are single precision already, so the two must agree to the bit.
    for (const float radians : {0.0f, 2.2f, -2.2f, 0.5f, 3.14159265f, -9.0f, 100.0f}) {
        verify(data::angle_through_single(radians) == fx_angle(radians), "a heading");
    }
    verify(data::angle_through_single(2.2000000001) == fx_angle(2.2f), "through single precision");
    verify(data::angle_through_single(std::numeric_limits<double>::quiet_NaN()) == mow::sim::Angle::zero(), "NaN");
}

TEST(terrain_interpolates_steep_ground_to_five_millimetres_at_forty_kilometres) {
    // 40 km across 319 gaps is 125.4 m a cell; a slope of 2 climbs 250 m a cell. The position in
    // a cell is kept to 1/65536, so the height is good to 250/65536 = 3.8 mm at worst (the old
    // floats were good to about a centimetre at these heights).
    const std::string path = temp_file("steep_terrain.json");
    std::vector<float> data(320 * 320, 0.0f);
    for (int row = 0; row < 320; ++row)
        for (int column = 0; column < 320; ++column) data[row * 320 + column] = static_cast<float>(column) * 250.0f;
    write_heightfield(path, 320, 320, data);
    Terrain terrain;
    terrain.set_world_bounds(fx(40000.0f), fx(40000.0f));
    terrain.load_from_file(path);
    const double cell = 40000.0 / 319.0;
    for (const double world : {-19999.0, -12345.678, -1.0, 0.0, 777.7, 15000.123, 19999.0}) {
        const double exact = (world + 20000.0) / cell * 250.0;
        const double got = static_cast<double>(terrain.height_at(Fixed::from_ratio(static_cast<std::int64_t>(world * 1000.0), 1000), Fixed::zero()).raw()) / 65536.0;
        verify(std::abs(got - exact) < 0.005, "within five millimetres of the exact ramp");
    }
}

TEST(terrain_state_round_trips_as_integers) {
    const std::string path = temp_file("roundtrip_terrain.json");
    std::vector<float> data(320 * 320);
    for (size_t i = 0; i < data.size(); ++i) data[i] = static_cast<float>(i % 977) * 0.37f;
    write_heightfield(path, 320, 320, data);
    Terrain a;
    a.set_world_bounds(fx(40000.0f), fx(30000.0f));
    a.load_from_file(path, fx(1.5f));
    a.flatten_rect(fx(100.0f), fx(200.0f), fx(300.0f), fx(300.0f), fx(42.0f));
    mow::sim::ByteWriter out;
    a.write(out);
    Terrain b;
    mow::sim::ByteReader in(out.data());
    verify(b.read(in) && in.remaining() == 0, "read what was written");
    verify(b.data() == a.data() && b.revision() == a.revision(), "same heights and revision");
    verify(b.height_at(Fixed::from_int(123), Fixed::from_int(-4567)) == a.height_at(Fixed::from_int(123), Fixed::from_int(-4567)), "same answers");
}
