// The ground and what can be seen over it, pinned to the bit (S24b-3 5A2): the heights every shipped
// heightfield gives at every scale the game loads it at, the heights the map editor reads and the
// text it writes, what the sight grid samples and sees over that ground, the side of a sight cell a
// position on its edge is on, and the ground earthworks leave at places no number type holds exactly.
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "map/heightfield_file.hpp"
#include "bridge/arguments.hpp"
#include "content/file_host_io.hpp"
#include "content/scenario_loader.hpp"
#include "map/map_loader.hpp"
#include "mow/sim/bytes.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;

namespace {

void require(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error(what);
}

struct Digest {
    std::uint64_t hash = 1469598103934665603ULL;
    void add(std::uint64_t value) {
        for (int byte = 0; byte < 8; ++byte) {
            hash ^= (value >> (byte * 8)) & 255u;
            hash *= 1099511628211ULL;
        }
    }
    void add(float value) { add(static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(value))); }
    std::string text() const {
        char out[24];
        std::snprintf(out, sizeof(out), "%016llx", static_cast<unsigned long long>(hash));
        return out;
    }
};

std::string heights_of(const Terrain& terrain) {
    Digest digest;
    for (const Fixed height : terrain.data()) digest.add(static_cast<std::uint64_t>(height.raw()));
    return std::to_string(terrain.data().size()) + " " + digest.text();
}

// Where the generated villages and roads came out: they are chosen from the ground's heights.
std::string layout_of(const Simulation& simulation) {
    Digest digest;
    for (const GeneratedBuilding& building : simulation.layout().buildings) {
        digest.add(fl(building.x));
        digest.add(fl(building.y));
        digest.add(static_cast<std::uint64_t>(building.type));
    }
    for (const auto& road : simulation.road_network().segments()) {
        digest.add(static_cast<std::uint64_t>(road.start_x.raw()));
        digest.add(static_cast<std::uint64_t>(road.start_y.raw()));
        digest.add(static_cast<std::uint64_t>(road.end_x.raw()));
        digest.add(static_cast<std::uint64_t>(road.end_y.raw()));
    }
    return std::to_string(simulation.layout().buildings.size()) + " " + digest.text();
}

// What the sight grid holds: the heights it sampled, then what each side sees.
std::string sight_of(const Simulation& simulation) {
    const VisionMap& vision = simulation.vision_map();
    mow::sim::ByteWriter heights, cells;
    vision.write_heights(heights);
    vision.write(cells);
    Digest ground, seen;
    for (const std::uint8_t byte : heights.data()) ground.add(static_cast<std::uint64_t>(byte));
    for (const std::uint8_t byte : cells.data()) seen.add(static_cast<std::uint64_t>(byte));
    std::size_t lit = 0;
    for (const FactionId side : {FactionId::ELITE_PRECISION, FactionId::MASS_WARFARE}) {
        for (const std::uint8_t cell : vision.cells(side)) lit += cell != 0 ? 1 : 0;
    }
    return "heights " + ground.text() + " cells " + std::to_string(lit) + " " + seen.text();
}

ScenarioDefinition broken_strait(double scale) {
    content::install_file_host_io();
    ScenarioDefinition definition;
    const std::string problem = content::load_scenario("data/scenarios/broken_strait/scenario.json", definition, scale);
    require(problem.empty(), problem);
    return definition;
}

void build(Simulation& simulation, const ScenarioDefinition& definition) {
    const std::string problem = simulation.build_world(definition);
    require(problem.empty(), problem);
}

}  // namespace

TEST(every_shipped_heightfield_is_stored_as_the_same_heights_at_every_scale) {
    struct Row { double map_scale; const char* heights; const char* layout; };
    const Row rows[] = {
        {0.125, "102400 0e77e1d25d1007e4", "46 3cabd6de39f32c53"},
        {0.25, "102400 2e5426e260fdd0a6", "80 93f9273e9996e5b8"},
        {0.5, "102400 91cf17611211f574", "62 6583f433d305c0dc"},
        {1.0, "102400 8fbc21ae664914aa", "244 57ea196af4b61ec0"},
        {2.0, "102400 3a4cc0e13d996feb", "520 e7cfac80055bff44"},
    };
    std::string all;
    for (const Row& row : rows) {
        Simulation simulation;
        build(simulation, broken_strait(row.map_scale));
        const std::string heights = heights_of(test_access(simulation).terrain()), layout = layout_of(simulation);
        if (heights != row.heights || layout != row.layout) {
            all += "\n" + std::to_string(row.map_scale) + " [" + heights + "] [" + layout + "]";
        }
    }
    // Scales that no figure holds exactly, and the other shipped 320 square field.
    struct Odd { const char* file; float scale; const char* heights; };
    const Odd odd[] = {
        {"godot/project/scenarios/terrain.json", 0.7f, "102400 9e10b4a58abb0b5d"},
        {"godot/project/scenarios/terrain.json", 1.3f, "102400 4f7b208d55cf7e7e"},
        {"test_maps/entity_test/terrain.json", 1.0f, "102400 a15016bf7c34e2d6"},
        {"test_maps/entity_test/terrain.json", 0.1f, "102400 76a08a267bc9b70d"},
    };
    for (const Odd& row : odd) {
        ScenarioDefinition definition = broken_strait(1.0);
        definition.terrain_path = row.file;
        definition.terrain_scale = fx(row.scale);
        definition.layout.present = false;
        Simulation simulation;
        build(simulation, definition);
        const std::string heights = heights_of(test_access(simulation).terrain());
        if (heights != row.heights) all += std::string("\n") + row.file + " x" + std::to_string(row.scale) + " [" + heights + "]";
    }
    require(all.empty(), "changed:" + all);
}

TEST(a_terrain_height_scale_that_is_no_scale_is_refused) {
    // (A definition cannot hold a scale that is not a number: the reader of the files refuses one,
    // tests/test_world_builder.cpp.)
    for (const float bad : {0.0f, -1.0f}) {
        ScenarioDefinition definition = broken_strait(1.0);
        definition.terrain_scale = fx(bad);
        definition.layout.present = false;
        Simulation simulation;
        require(!simulation.build_world(definition).empty(), "a bad scale built a world: " + std::to_string(bad));
    }
}

// The map editor keeps heights in single precision, as it reads them, not as the ground stores them.
TEST(the_map_loader_reads_the_heights_of_a_shipped_field_unchanged) {
    content::install_file_host_io();
    const auto folder = std::filesystem::temp_directory_path() / "mow_pin_map";
    std::filesystem::create_directories(folder);
    std::filesystem::copy_file("godot/project/scenarios/terrain.json", folder / "terrain.json",
                               std::filesystem::copy_options::overwrite_existing);
    {
        std::ofstream header(folder / "pin.map", std::ios::trunc);
        header << "map_version: \"1.0\"\nid: \"pin\"\nname: \"Pin\"\ndimensions:\n  width: 40000\n  height: 40000\n"
                  "  tile_size: 125\n  max_elevation: 3000\n";
    }
    MapLoader loader;
    const auto map = loader.load_map(folder / "pin.map");
    require(map.has_value(), "the map loads");
    Digest digest;
    for (const float height : map->terrain_heights) digest.add(height);
    const std::string actual = std::to_string(map->terrain_heights.size()) + " " + digest.text();
    require(actual == "102400 354907a8ab4aeda1", "changed: [" + actual + "]");
}

TEST(a_heightfield_is_written_as_the_same_text) {
    content::install_file_host_io();
    const std::string path = temp_file("pin_heightfield.json");
    write_heightfield(path, 4, 2, {-19.99f, 0.1f, 2301.84f, 1.0f / 3.0f, -286.45f, 0.0f, 1.0e-7f, 123456.79f});
    std::ifstream file(path, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    require(text == R"json({"format":"heightfield","version":1,"width":4,"height":2,"heights":[-19.9899998,0.100000001,2301.84009,0.333333343,-286.450012,0,1.00000001e-07,123456.789]})json",
            "changed: [" + text + "]");
}

TEST(the_sight_grid_samples_and_sees_the_same_over_real_ground) {
    struct Row { double map_scale; const char* at_start; const char* later; };
    const Row rows[] = {
        {0.125, "heights 776b95a87da80bf9 cells 117 305e9810eca1063c",
         "heights 776b95a87da80bf9 cells 117 305e9810eca1063c"},
        {1.0, "heights c1af2c9914f9f7e6 cells 122 b5d23b48d68cdde3",
         "heights c1af2c9914f9f7e6 cells 127 d30edfee81677863"},
    };
    std::string all;
    for (const Row& row : rows) {
        Simulation simulation;
        build(simulation, broken_strait(row.map_scale));
        const std::string at_start = sight_of(simulation);
        for (int tick = 0; tick < 600; ++tick) simulation.step();
        const std::string later = sight_of(simulation);
        if (at_start != row.at_start || later != row.later) {
            all += "\n" + std::to_string(row.map_scale) + " [" + at_start + "] [" + later + "]";
        }
    }
    require(all.empty(), "changed:" + all);
}

// A place a hair short of the line between two sight cells is in the first of them: the sight grid
// is asked about positions rounded down, never to the nearest 1/65536.
TEST(sight_questions_about_a_position_round_it_down) {
    Simulation simulation;
    simulation.start();
    test_access(simulation).enable_ai(false);
    test_access(simulation).configure_world_size(fx(8000.0f), fx(8000.0f));
    const EntityId post = test_access(simulation).create_faction_base(FactionId::ELITE_PRECISION, fx(400.0f), fx(50.0f));
    const EntityId other = test_access(simulation).create_faction_base(FactionId::MASS_WARFARE, fx(-3000.0f), fx(-3000.0f));
    require(post != INVALID_ENTITY && other != INVALID_ENTITY, "two command posts");
    test_access(simulation).begin_match(post, other);
    const float hair = -1.0e-20f;
    require(fx(hair) == Fixed::zero(), "to the nearest 1/65536 the hair is on the line");
    // The host's question (src/bridge/arguments.hpp), which is where a number that is not Fixed yet arrives.
    constexpr FactionId side = FactionId::ELITE_PRECISION;
    require(bridge::can_see(simulation, side, 0.0f, 50.0f, false), "on the line is in the watched cell");
    require(!bridge::can_see(simulation, side, hair, 50.0f, false), "a hair west of it is not");
    require(!bridge::can_see(simulation, side, hair, 50.0f, true), "nor in the sky");
    require(bridge::can_see(simulation, side, 0.0f, 50.0f, true), "the sky on the line is");
    require(!simulation.is_position_visible_to(side, fx_down(hair), fx(50.0f)) &&
                simulation.is_position_visible_to(side, Fixed::zero(), fx(50.0f)),
            "by either question, of the position rounded down");
    const float none = std::numeric_limits<float>::quiet_NaN(), endless = std::numeric_limits<float>::infinity();
    for (const float bad : {none, endless, -endless, 1.0e30f, -1.0e30f}) {
        require(!bridge::can_see(simulation, side, bad, 50.0f, false), "nobody sees nowhere");
        require(!bridge::can_see(simulation, side, 50.0f, bad, true), "nor its sky");
    }
    for (const Fixed off : {Fixed::max(), Fixed::min()}) {
        require(!simulation.can_see(side, off, fx(50.0f)) && !simulation.can_see_sky(side, fx(50.0f), off) &&
                    !simulation.is_position_visible_to(side, off, fx(50.0f)),
                "nor the ends of the number range");
    }
}

// Earthworks ordered at a place given to the hundredth of a metre, which no binary fraction holds,
// close to the middle of a small map, where single precision is finer than Fixed. Since the build
// grid the order is snapped to a quarter-metre build cell as it enters, so the first and last rows
// were pinned again (the other two snap onto the same height samples as before).
TEST(earthworks_at_places_no_binary_fraction_holds_leave_the_same_ground) {
    content::install_file_host_io();
    std::vector<float> data(320 * 320, 0.0f);
    for (int row = 0; row < 320; ++row) {
        for (int column = 0; column < 320; ++column) {
            data[row * 320 + column] = 0.5f * static_cast<float>(column) + 0.013f * static_cast<float>(row);
        }
    }
    const std::string path = temp_file("pin_slope_terrain.json");
    write_heightfield(path, 320, 320, data);
    struct Row { float x, y; const char* wanted; };
    const Row rows[] = {
        {10.37f, -20.11f, "102400 6a530811c031d464"},
        {-0.0000076f, 0.0000229f, "102400 1bbf7fd4de541c61"},
        {63.999996f, -127.00001f, "102400 920b34541cf0db35"},
        {-30.505f, 40.505f, "102400 a2250fc0c48e4d93"},
    };
    std::string all;
    for (const Row& row : rows) {
        Simulation simulation;
        simulation.start();
        test_access(simulation).enable_ai(false);
        test_access(simulation).configure_world_size(fx(319.0f), fx(319.0f));
        const EntityId post = test_access(simulation).create_faction_base(FactionId::ELITE_PRECISION, fx(-120.0f), fx(120.0f));
        test_access(simulation).terrain().load_from_file(path);
        auto& store = test_access(simulation).production_manager().storages().at(post).tactical;
        store.materials = {Amount::from_int(100000), Amount::from_int(100000), Amount::zero()};
        store.fuel = {Amount::from_int(100000), Amount::from_int(100000)};
        require(simulation.issue_faction_structure_command(FactionId::ELITE_PRECISION, 0, fx(row.x), fx(row.y)) == 1,
                "the order is accepted");
        const std::uint32_t revision = test_access(simulation).terrain().revision();
        for (int tick = 0; tick < 20 * 90 && test_access(simulation).terrain().revision() == revision; ++tick) simulation.step();
        require(test_access(simulation).terrain().revision() == revision + 1, "the ground is levelled");
        const std::string actual = heights_of(test_access(simulation).terrain());
        if (actual != row.wanted) all += "\n" + std::to_string(row.x) + " [" + actual + "]";
    }
    require(all.empty(), "changed:" + all);
}
