#include <map>
#include <stdexcept>
#include <string>

#include "map/heightfield_file.hpp"
#include "content/definitions.hpp"
#include "content/file_host_io.hpp"
#include "data/definition_source.hpp"
#include "mow/sim/amount.hpp"
#include "mow/sim/trig.hpp"
#include "simulation/terrain.hpp"
#include "test_framework.hpp"
#include "util/host_io.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

// A world with no disk: everything the rules code reads comes from this map.
class MemoryHost final : public HostIo {
public:
    std::map<std::string, std::string> files;
    std::string logged;
    std::optional<std::string> read_text(const std::string& path) override {
        const auto found = files.find(path);
        return found == files.end() ? std::nullopt : std::optional<std::string>(found->second);
    }
    bool write_text(const std::string& path, const std::string& text) override { files[path] = text; return true; }
    std::string data_path(const std::string& filename) override { return "memory/" + filename; }
    void log(const std::string& message) override { logged += message; }
};

// Puts the real file host back however the test ends.
struct RestoreFileHost {
    ~RestoreFileHost() { content::install_file_host_io(); }
};
}  // namespace

// What log_message takes. The build also tries to log a Fixed and an Amount and must fail
// (sim_cannot_log_fixed, sim_cannot_log_amount).
namespace {
enum class LogKind : unsigned char { ONE };
}  // namespace
static_assert(log_printable<int> && log_printable<unsigned long long> && log_printable<char> && log_printable<bool>);
static_assert(log_printable<float> && log_printable<decltype(1.0)> && log_printable<LogKind>);
static_assert(log_printable<const char*> && log_printable<char[8]> && log_printable<const void*> &&
              log_printable<decltype(nullptr)> && log_printable<const int&>);
static_assert(!log_printable<mow::sim::Fixed> && !log_printable<const mow::sim::Fixed&>);
static_assert(!log_printable<mow::sim::Amount> && !log_printable<mow::sim::Angle> && !log_printable<std::string>);

TEST(simulation_code_reads_writes_and_logs_only_through_the_host) {
    RestoreFileHost restore;
    MemoryHost memory;
    set_host_io(&memory);

    write_heightfield("virtual/field.json", 2, 2, {1.0f, 2.0f, 3.0f, 4.5f});
    check(memory.files.count("virtual/field.json") == 1, "terrain output went to the host, not to a file");
    const Heightfield field = read_heightfield("virtual/field.json");
    check(field.width == 2 && field.height == 2 && field.heights.size() == 4 && field.heights[3] == 4.5f,
          "terrain input came back from the host");

    bool missing_reported = false;
    try { read_heightfield("virtual/absent.json"); } catch (const std::runtime_error&) { missing_reported = true; }
    check(missing_reported, "a file the host does not have is reported as unavailable");

    log_message("tick %d of %s\n", 7, "test");
    check(memory.logged == "tick 7 of test\n", "diagnostics are delivered to the host");
}

TEST(with_no_host_installed_the_simulation_sees_an_empty_world) {
    RestoreFileHost restore;
    set_host_io(nullptr);
    check(!host_io().read_text("anything").has_value(), "reads find nothing");
    check(!host_io().write_text("anything", "x"), "writes fail");
    log_message("dropped");  // must not crash
    bool unavailable = false;
    try { read_heightfield("godot/project/scenarios/terrain.json"); } catch (const std::runtime_error&) { unavailable = true; }
    check(unavailable, "even a real file is unavailable until a host is installed");
}

namespace {
// What a call refused with, or "" if it did not.
template <class Call>
std::string refusal(Call call) {
    try { call(); } catch (const std::runtime_error& problem) { return problem.what(); }
    return {};
}
// Puts the data files' definitions back however the test ends.
struct RestoreContentDefinitions {
    ~RestoreContentDefinitions() { content::install_content_definitions(); }
};
}  // namespace

TEST(with_no_definition_source_the_simulation_has_no_data_but_its_own_figures) {
    RestoreContentDefinitions restore;
    set_definition_source(nullptr);
    DefinitionSource& none = definition_source();
    check(refusal([&] { none.unit_catalog(); }) == "Required game data is missing: unit_faction_stats.json", "units");
    check(refusal([&] { none.balance(); }) == "Required game data is missing: balance.json", "balance figures");
    check(refusal([&] { none.faction_start_data(); }) == "Required game data is missing: unit_faction_stats.json", "factions");
    check(refusal([&] { none.ai_doctrines(); }) == "Required game data is missing: ai_doctrines.json", "AI styles");
    check(refusal([&] { none.heightfield("hills"); }) == "Heightfield file unavailable: hills", "heightfields");
    check(none.research_projects().empty(), "no research");
    check(none.road_settings().width == Fixed::from_int(18) && none.road_settings().material_cost == Amount::from_int(180),
          "the built-in road figures");
    check(none.off_road_settings().unit_factors.size() == 9 &&
              none.off_road_settings().wear_per_meter == Fixed::from_ratio(2, 100), "the built-in off-road figures");
    Terrain terrain;
    check(refusal([&] { terrain.load_from_file("hills"); }) == "Heightfield file unavailable: hills", "the terrain asks the source");
}

TEST(the_terrain_takes_a_heightfield_definition_without_any_file) {
    HeightfieldDefinition field;
    field.width = field.height = Terrain::GRID_SIZE;
    field.heights.assign(static_cast<size_t>(Terrain::GRID_SIZE) * Terrain::GRID_SIZE, Fixed::from_int(7));
    Terrain terrain;
    terrain.load(field, Fixed::from_int(2), "made here");
    check(terrain.height_at(Fixed::zero(), Fixed::zero()) == Fixed::from_int(14), "the samples, scaled");
    check(refusal([&] { terrain.load(field, Fixed::zero(), "flat"); }) == "Terrain height scale must be positive: flat", "scale");
    field.heights.pop_back();
    check(refusal([&] { terrain.load(field, Fixed::one(), "short"); }) == "Heightfield size mismatch: short", "too few samples");
    field.width = 2;
    check(refusal([&] { terrain.load(field, Fixed::one(), "small"); }) == "Terrain must be a 320 square grid: small", "size");
    check(terrain.height_at(Fixed::zero(), Fixed::zero()) == Fixed::from_int(14), "a refused grid changes nothing");
}

TEST(the_content_definitions_read_the_data_through_the_host_and_refuse_bad_files) {
    RestoreFileHost restore;
    const std::string balance_figures = read_game_data("balance.json");
    MemoryHost memory;
    set_host_io(&memory);
    content::install_content_definitions();
    DefinitionSource& source = definition_source();

    check(refusal([&] { source.unit_catalog(); }) == "Required game data is missing: memory/unit_faction_stats.json", "units");
    check(refusal([&] { source.ai_doctrines(); }) == "Required game data is missing: memory/ai_doctrines.json", "AI styles");
    check(refusal([&] { source.balance(); }) == "Required game data is missing: memory/balance.json", "balance figures");
    check(source.research_projects().empty() &&
              memory.logged == "Warning: memory/research_projects.json not found, using empty research data\n",
          "no research file means no research, with a warning");
    memory.files["memory/research_projects.json"] = "{";
    check(refusal([&] { source.research_projects(); }) == "Failed to parse JSON from memory/research_projects.json", "research");
    memory.files["memory/unit_faction_stats.json"] = "{\"unit_types\": [1e400]}";
    memory.files["memory/balance.json"] = balance_figures;
    check(refusal([&] { source.unit_catalog(); }) == "Unit data is not valid JSON", "a number too large to read spoils the file");

    // Road figures: what is given is held within limits, and anything unusable keeps the built-in one.
    check(source.road_settings().width == Fixed::from_int(18), "no road file");
    memory.files["memory/road_network.json"] =
        "{\"width\": 0, \"material_cost\": 77.6, \"construction_time_base_seconds\": \"soon\","
        " \"construction_time_per_meter\": 1e300, \"traversal_cost\": 99}";
    const RoadSettings road = source.road_settings();
    check(road.width == Fixed::one() && road.material_cost.raw() == 77600000, "the width's floor and the exact price");
    check(road.construction_time_base_seconds == Fixed::from_int(8) &&
              road.construction_time_per_meter == Fixed::from_ratio(1, 300) && road.traversal_cost == Fixed::from_int(4),
          "text and a figure single precision cannot hold are ignored; a high cost is held at its limit");

    const auto heightfield = [&source](const char* name) { return refusal([&] { source.heightfield(name); }); };
    check(heightfield("absent") == "Heightfield file unavailable: absent", "missing");
    memory.files["bad"] = "{\"format\": ";
    check(heightfield("bad") == "Heightfield is not valid JSON: bad", "not JSON");
    memory.files["odd"] = "{\"format\": \"picture\", \"width\": 1, \"height\": 1, \"heights\": [0]}";
    check(heightfield("odd") == "Malformed heightfield: odd", "another format");
    for (const char* sizes : {"\"width\": 2, \"height\": 2", "\"width\": -1, \"height\": -1", "\"width\": 0.5, \"height\": 1",
                              "\"width\": 1e30, \"height\": 1e30"}) {
        memory.files["short"] = std::string("{\"format\": \"heightfield\", ") + sizes + ", \"heights\": [0]}";
        check(heightfield("short") == "Heightfield size mismatch: short", "sizes that do not fit the samples");
    }
    std::string samples = "\"high\"";
    for (int i = 1; i < Terrain::GRID_SIZE * Terrain::GRID_SIZE; ++i) samples += ",0";
    memory.files["words"] = "{\"format\": \"heightfield\", \"width\": 320, \"height\": 320, \"heights\": [" + samples + "]}";
    check(heightfield("words") == "Not a number", "a sample that is not a number");
    memory.files["small"] = "{\"format\": \"heightfield\", \"width\": 2, \"height\": 1, \"heights\": [0, \"x\"]}";
    Terrain terrain;
    check(refusal([&] { terrain.load_from_file("small"); }) == "Terrain must be a 320 square grid: small",
          "another size is refused by its size, whatever its samples");
}
