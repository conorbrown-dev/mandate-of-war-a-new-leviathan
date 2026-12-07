// The content hash (S25b): what changes it, what does not, and that peers with other content are
// refused at the handshake.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "content/content_hash.hpp"
#include "content/definitions.hpp"
#include "content/file_host_io.hpp"
#include "content/match_replay.hpp"
#include "content/scenario_loader.hpp"
#include "mod/mod_manifest.hpp"
#include "mow/net/lockstep.hpp"
#include "mow/net/loopback.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "util/host_io.hpp"
#include "support/simulation_test_access.hpp"

using namespace rts;
namespace fs = std::filesystem;

namespace {

void check(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error(what);
}

std::string file_key(const fs::path& path) { return fs::weakly_canonical(path).generic_string(); }

std::string text_of(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    check(static_cast<bool>(input), "cannot read " + path.generic_string());
    std::ostringstream text;
    text << input.rdbuf();
    return text.str();
}

// The game's files, with some of them given other text, noting which were read.
class EditedData : public HostIo {
public:
    EditedData() {
        content::install_file_host_io();
        files_ = &host_io();
        set_host_io(this);
    }
    ~EditedData() override { content::install_file_host_io(); }
    std::optional<std::string> read_text(const std::string& path) override {
        const std::string key = file_key(path);
        read.insert(key);
        const auto edit = edits.find(key);
        return edit != edits.end() ? std::optional<std::string>(edit->second) : files_->read_text(path);
    }
    bool write_text(const std::string&, const std::string&) override { return false; }
    std::string data_path(const std::string& filename) override { return files_->data_path(filename); }
    void log(const std::string&) override {}

    std::map<std::string, std::string> edits;
    std::set<std::string> read;

private:
    HostIo* files_ = nullptr;
};

// Everything a Broken Strait match is played from, loaded afresh through the host.
struct Loaded {
    std::string hash;      // empty when the content was refused
    std::string refusal;
};

class Loader {
public:
    explicit Loader(EditedData& host) : host_(host) {}

    Loaded load(uint32_t map_km = 40) {
        try {
            const content::GameDefinitions definitions = content::read_definitions(definition_source());
            ReplaySetup setup;
            setup.scenario_id = "broken_strait";
            setup.map_size_km = map_km;
            ScenarioDefinition scenario;
            if (std::string problem = content::load_match_scenario(setup, scenario); !problem.empty()) return {{}, problem};
            return {content::to_hex(content::content_hash(definitions, scenario, &terrain(scenario.terrain_path))), {}};
        } catch (const std::exception& error) {
            return {{}, error.what()};
        }
    }

private:
    // The heightfield takes far longer to read than everything else, so it is kept while its
    // file is not edited.
    const HeightfieldDefinition& terrain(const std::string& path) {
        const bool edited = host_.edits.contains(file_key(path));
        if (edited || !kept_ || kept_path_ != path) {
            HeightfieldDefinition field = definition_source().heightfield(path);
            if (edited) {
                other_ = std::move(field);
                return other_;
            }
            kept_ = std::move(field);
            kept_path_ = path;
        }
        // The host is still asked, so that it notes the file as read.
        host_.read.insert(file_key(path));
        return *kept_;
    }
    EditedData& host_;
    std::optional<HeightfieldDefinition> kept_;
    HeightfieldDefinition other_;
    std::string kept_path_;
};

// --- A small JSON reader of the test's own, which keeps where each number stands ---------------

struct Node {
    char kind = 'v';            // 'o' object, 'a' array, 'n' number, 'v' any other value
    std::string text;           // a number or other value as written, quotes included
    std::size_t begin = 0;
    std::vector<std::pair<std::string, Node>> members;   // of an object (key as written) or array
};

class Scanner {
public:
    explicit Scanner(const std::string& text) : text_(text) {
        if (text_.rfind("\xEF\xBB\xBF", 0) == 0) at_ = 3;
    }
    Node value() {
        space();
        Node node;
        node.begin = at_;
        const char first = peek();
        if (first == '{' || first == '[') {
            node.kind = first == '{' ? 'o' : 'a';
            const char close = first == '{' ? '}' : ']';
            ++at_;
            for (space(); peek() != close; space()) {
                std::string key;
                if (node.kind == 'o') {
                    key = string_token();
                    space();
                    check(peek() == ':', "a colon after a key");
                    ++at_;
                }
                Node child = value();
                node.members.emplace_back(std::move(key), std::move(child));
                space();
                if (peek() == ',') ++at_;
            }
            ++at_;
        } else if (first == '"') {
            node.text = string_token();
        } else {
            const std::size_t from = at_;
            while (at_ < text_.size() && std::string(",]} \t\r\n").find(text_[at_]) == std::string::npos) ++at_;
            node.text = text_.substr(from, at_ - from);
            if (first == '-' || (first >= '0' && first <= '9')) node.kind = 'n';
        }
        return node;
    }

private:
    char peek() const {
        check(at_ < text_.size(), "the JSON ends early");
        return text_[at_];
    }
    void space() {
        while (at_ < text_.size() && std::string(" \t\r\n").find(text_[at_]) != std::string::npos) ++at_;
    }
    std::string string_token() {
        const std::size_t from = at_;
        check(peek() == '"', "a string");
        for (++at_; peek() != '"'; ++at_) {
            if (peek() == '\\') ++at_;
        }
        ++at_;
        return text_.substr(from, at_ - from);
    }
    const std::string& text_;
    std::size_t at_ = 0;
};

struct NumberAt {
    std::string pointer;
    std::size_t begin = 0;
    std::string text;
};

void numbers_of(const Node& node, const std::string& pointer, std::vector<NumberAt>& out) {
    if (node.kind == 'n') out.push_back({pointer, node.begin, node.text});
    for (std::size_t index = 0; index < node.members.size(); ++index) {
        const std::string& key = node.members[index].first;
        const std::string step = node.kind == 'o' ? key.substr(1, key.size() - 2) : std::to_string(index);
        numbers_of(node.members[index].second, pointer + "/" + step, out);
    }
}

// The same document written another way: an object's members back to front, other spacing, other
// line ends. Every number and string is written as it was.
void rewrite(const Node& node, std::string& out, const std::string& newline, const std::string& indent, int depth) {
    if (node.kind != 'o' && node.kind != 'a') {
        out += node.text;
        return;
    }
    const auto line = [&](int level) {
        out += newline;
        for (int i = 0; i < level; ++i) out += indent;
    };
    out += node.kind == 'o' ? '{' : '[';
    for (std::size_t index = 0; index < node.members.size(); ++index) {
        const auto& member = node.members[node.kind == 'o' ? node.members.size() - 1 - index : index];
        if (index > 0) out += ',';
        line(depth + 1);
        if (node.kind == 'o') out += member.first + (indent.empty() ? ":" : " :  ");
        rewrite(member.second, out, newline, indent, depth + 1);
    }
    line(depth);
    out += node.kind == 'o' ? '}' : ']';
}

// Other values for a number, near enough to be accepted where any change is.
std::vector<std::string> other_values(const std::string& written) {
    const double value = std::stod(written);
    const auto text = [](double figure) {
        char buffer[40];
        std::snprintf(buffer, sizeof buffer, "%.10g", figure);
        return std::string(buffer);
    };
    // (The last moves an id past the ids in use.)
    if (written.find_first_of(".eE") == std::string::npos) {
        return {text(value + 1), text(value - 1), text(value * 2 + 3), text(value + 200)};
    }
    const double step = std::max(0.001, std::abs(value) * 0.01);
    return {text(value + step), text(value + 0.05), text(value + 1), text(value - step), text(value * 0.5 + 0.0007)};
}

// The files under data/ that no match reads, and why changing them cannot matter to one.
struct UnreadFiles { const char* prefix; const char* why; };
const UnreadFiles kUnreadFiles[] = {
    {"data/balance_matchups.json", "the armies rts_balance_benchmark sets against each other; no match reads it"},
    {"data/generated_units/",
     "generated unit drafts and their meshes: art pipeline output. A mod's unit is hashed from the mod that loads it"},
    {"data/provenance/", "records of where models came from"},
};

// The numbers in files a match does read that change nothing the rules are given.
struct IgnoredNumber { const char* file; const char* pointer; const char* why; };
constexpr const char* kVersionNobodyReads = "the file's format version, which its reader does not look at";
const IgnoredNumber kIgnoredNumbers[] = {
    {"data/ai_doctrines.json", "/version", kVersionNobodyReads},
    {"data/scenarios/broken_strait/layout.json", "/version", kVersionNobodyReads},
    {"data/scenarios/broken_strait/settlements.json", "/version", kVersionNobodyReads},
    {"data/scenarios/broken_strait/sites.json", "/version", kVersionNobodyReads},
    {"data/unit_faction_stats.json", "/version", kVersionNobodyReads},
};

std::vector<fs::path> data_files() {
    std::vector<fs::path> files;
    for (const auto& entry : fs::recursive_directory_iterator("data")) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());   // total-order: paths in one folder tree are distinct
    return files;
}

}  // namespace

TEST(changing_any_number_in_the_data_files_changes_the_content_hash_or_refuses_the_load) {
    (void)content::simulation_definitions();   // the keys the readers look units up by, from the real files
    EditedData host;
    Loader loader(host);
    const Loaded shipped = loader.load();
    check(!shipped.hash.empty(), "the shipped content loads: " + shipped.refusal);
    const std::set<std::string> read = host.read;

    std::set<std::string> ignored;
    for (const IgnoredNumber& entry : kIgnoredNumbers) ignored.insert(std::string(entry.file) + " " + entry.pointer);
    std::set<std::string> unaffected;
    std::set<const UnreadFiles*> used;
    std::size_t changed = 0, refused = 0, files_walked = 0;
    for (const fs::path& path : data_files()) {
        const std::string name = path.generic_string();
        const UnreadFiles* exception = nullptr;
        for (const UnreadFiles& entry : kUnreadFiles) {
            if (name.rfind(entry.prefix, 0) == 0) exception = &entry;
        }
        const std::string key = file_key(path);
        // The list of unread files is exact: what it names is never opened, and all else is.
        check(read.contains(key) == (exception == nullptr),
              name + (exception ? " is listed as unread but a match reads it" : " is not read by a match: list it, with why"));
        if (exception) {
            used.insert(exception);
            continue;
        }
        ++files_walked;
        const std::string original = text_of(path);
        std::vector<NumberAt> numbers;
        numbers_of(Scanner(original).value(), "", numbers);
        for (const NumberAt& number : numbers) {
            bool different = false, same = false;
            for (const std::string& other : other_values(number.text)) {
                std::string edited = original;
                edited.replace(number.begin, number.text.size(), other);
                host.edits = {{key, edited}};
                const Loaded loaded = loader.load();
                if (loaded.hash.empty()) continue;
                if (loaded.hash != shipped.hash) {
                    different = true;
                    break;
                }
                same = true;
            }
            if (different) ++changed;
            else if (!same) ++refused;
            else unaffected.insert(name + " " + number.pointer);
        }
        host.edits.clear();
    }
    check(used.size() == std::size(kUnreadFiles), "every entry of the unread list names a file there is");
    std::string wrong;
    for (const std::string& number : unaffected) {
        if (!ignored.contains(number)) wrong += "\n  changes nothing and is not listed: " + number;
    }
    for (const std::string& number : ignored) {
        if (!unaffected.contains(number)) wrong += "\n  listed as changing nothing, but it does (or is gone): " + number;
    }
    check(wrong.empty(), "the list of numbers that change nothing is not exact:" + wrong);
    std::printf("  content hash walk: %zu files, %zu numbers change the hash, %zu are only refused, %zu change nothing\n",
                files_walked, changed, refused, unaffected.size());
    check(files_walked >= 10 && changed > 1000, "the walk found the data");
    check(loader.load().hash == shipped.hash, "and the files as they are still give the same hash");
}

TEST(rewriting_a_data_file_without_changing_it_keeps_the_content_hash) {
    (void)content::simulation_definitions();
    EditedData host;
    Loader loader(host);
    const Loaded shipped = loader.load();
    check(!shipped.hash.empty(), shipped.refusal);
    const std::set<std::string> read = host.read;
    check(read.size() >= 12, "the data files, the heightfield and the power grid are all among those read");

    std::map<std::string, std::string> all;
    for (const std::string& key : read) {
        const std::string original = text_of(key);
        const Node document = Scanner(original).value();
        for (const auto& [newline, indent] : {std::pair<std::string, std::string>{"\r\n", "\t\t"}, {"", ""}}) {
            std::string written;
            rewrite(document, written, newline, indent, 0);
            check(written != original, "written another way: " + key);
            all[key] = written;
            // The heightfield's hundred thousand samples are read once each way, with all the rest.
            if (key.find("terrain.json") != std::string::npos) continue;
            host.edits = {{key, written}};
            const Loaded loaded = loader.load();
            check(loaded.hash == shipped.hash, "the same hash with " + key + " rewritten " + loaded.refusal);
        }
    }
    host.edits = all;
    check(loader.load().hash == shipped.hash, "and with every file rewritten at once");
}

TEST(the_content_hash_covers_the_map_the_match_setup_and_mods_but_not_where_files_are) {
    (void)content::simulation_definitions();
    EditedData host;
    Loader loader(host);
    const std::string shipped = loader.load().hash;
    check(!shipped.empty() && loader.load(80).hash != shipped, "another map size is another match");

    // One sample of the heightfield, which lies outside data/.
    ReplaySetup setup;
    setup.scenario_id = "broken_strait";
    ScenarioDefinition scenario;
    check(content::load_match_scenario(setup, scenario).empty(), "the scenario loads");
    check(content::to_hex(content::match_content_hash(scenario)) == shipped,
          "a host's hash is that of the files the simulation plays by");
    const std::string heights = text_of(scenario.terrain_path);
    std::vector<NumberAt> samples;
    numbers_of(Scanner(heights).value(), "", samples);
    const NumberAt& sample = samples.back();
    std::string edited = heights;
    edited.replace(sample.begin, sample.text.size(), other_values(sample.text).front());
    host.edits = {{file_key(scenario.terrain_path), edited}};
    check(loader.load().hash != shipped, "a changed height");
    host.edits.clear();

    // The power grid, which the scenario names outside data/ too.
    const std::string grid_path = "godot/project/scenarios/power_grid.json";
    const std::string grid = text_of(grid_path);
    std::vector<NumberAt> grid_numbers;
    numbers_of(Scanner(grid).value(), "", grid_numbers);
    bool grid_covered = false;
    for (const NumberAt& number : grid_numbers) {
        if (number.pointer.find("position") == std::string::npos) continue;
        std::string moved = grid;
        moved.replace(number.begin, number.text.size(), other_values(number.text).front());
        host.edits = {{file_key(grid_path), moved}};
        grid_covered = loader.load().hash != shipped;
        break;
    }
    check(grid_covered, "a moved power node");
    host.edits.clear();

    // The same scenario reached by another path: in full if the data root is relative, and the other
    // way round (a test run before may have set RTS_DATA_ROOT).
    const fs::path relative = "data/scenarios/broken_strait/scenario.json";
    const fs::path other = fs::path(scenario.terrain_path).is_absolute() ? relative : fs::absolute(relative);
    ScenarioDefinition elsewhere;
    check(content::load_scenario(other.generic_string(), elsewhere).empty(), "loads by another path");
    check(elsewhere.terrain_path != scenario.terrain_path, "which names the heightfield differently");
    check(content::to_hex(content::match_content_hash(elsewhere)) == shipped, "the path is not content");

    // The setup's overrides are part of what is hashed.
    ReplaySetup seeded = setup;
    seeded.has_seed = true;
    seeded.seed = 12345;
    ScenarioDefinition other_layout;
    check(content::load_match_scenario(seeded, other_layout).empty(), "loads");
    check(content::to_hex(content::match_content_hash(other_layout)) != shipped, "another layout seed");
}

TEST(the_content_hash_covers_the_units_that_loaded_mods_add) {
    content::install_file_host_io();
    ReplaySetup setup;
    setup.scenario_id = "broken_strait";
    ScenarioDefinition scenario;
    check(content::load_match_scenario(setup, scenario).empty(), "the scenario loads");
    const content::ContentHash bare = content::match_content_hash(scenario);
    ModManager none;
    check(content::match_content_hash(scenario, &none) == bare, "no mods, no difference");

    const fs::path work = fs::temp_directory_path() / "mow_content_hash_mods";
    fs::create_directories(work);
    fs::copy("test_mods", work, fs::copy_options::recursive | fs::copy_options::overwrite_existing);
    const auto hash_with_mods = [&]() {
        ModManager mods;
        check(mods.load_mod_batch({work / "base_content", work / "test_mod_1"}), "the test mods load");
        check(!mods.generated_units().empty(), "and add a unit");
        return content::match_content_hash(scenario, &mods);
    };
    const content::ContentHash modded = hash_with_mods();
    check(modded != bare, "a mod's unit is content");
    const fs::path unit = work / "test_mod_1" / "units" / "test_mod_1_t1_heavy.json";
    std::string text = text_of(unit);
    std::vector<NumberAt> numbers;
    numbers_of(Scanner(text).value(), "", numbers);
    int covered = 0;
    for (const char* field : {"/health", "/speed", "/view_range", "/attack_range", "/attack_damage", "/attack_cooldown"}) {
        const auto number = std::find_if(numbers.begin(), numbers.end(),
                                         [field](const NumberAt& n) { return n.pointer == field; });
        check(number != numbers.end(), std::string("the mod unit has ") + field);
        std::string changed = text;
        changed.replace(number->begin, number->text.size(), other_values(number->text).front());
        std::ofstream(unit, std::ios::binary | std::ios::trunc) << changed;
        if (hash_with_mods() != modded) ++covered;
        std::ofstream(unit, std::ios::binary | std::ios::trunc) << text;
    }
    check(covered == 6, "every figure of a mod's unit that spawning reads");
    check(hash_with_mods() == modded, "restored");
}

// The bytes behind the hash are the same from every compiler. This content is made here, so that
// a change of balance does not move the figure. A new figure or field does: pin the new value.
// A change in how the same fields are written also raises kContentHashScheme.
TEST(the_content_hash_of_fixed_content_is_the_same_on_every_compiler) {
    content::GameDefinitions definitions;
    definitions.balance.fuel.shipment_load = Amount::from_int(2000);
    definitions.balance.unit_defaults.steering_reverse_preference_angle = mow::sim::Angle::from_raw(0x59A2D537u);
    definitions.balance.reinforcement.unit_id = 6;
    definitions.balance.reinforcement.unit_type = static_cast<UnitType>(6);
    UnitPrototype unit{};
    unit.name = "A unit";
    unit.type = static_cast<UnitType>(3);
    unit.build_time_seconds = legacy::Single::from_ratio(22, 10);
    unit.research_prerequisites = {"one", "two"};
    unit.capabilities = {SeizureCapability::SECURE};
    unit.weapon.range = Fixed::from_ratio(1151, 10);
    definitions.units[unit.type] = unit;
    definitions.off_road.unit_factors[unit.type] = Fixed::from_ratio(11, 10);
    definitions.ai.doctrines.emplace_back();
    definitions.ai.doctrines.back().key = "style";
    ScenarioDefinition scenario;
    scenario.id = "made here";
    scenario.sides.resize(2);
    scenario.layout.clusters.resize(1);
    HeightfieldDefinition terrain{2, 1, {Fixed::from_int(-3), Fixed::from_ratio(1, 3)}};
    scenario.terrain_path = "anywhere";
    const std::string hash = content::to_hex(content::content_hash(definitions, scenario, &terrain));
    check(hash == "498c634acdc8941e5be1d8aff929bc03b929f2d680ab899ecafe7f7e33744680", "the pinned hash, got " + hash);
    scenario.terrain_path = "somewhere else";
    check(content::to_hex(content::content_hash(definitions, scenario, &terrain)) == hash, "the path is not hashed");
}

TEST(lockstep_peers_that_hold_other_content_are_refused_at_the_handshake) {
    using namespace mow::net;
    content::install_file_host_io();
    ReplaySetup setup;
    setup.scenario_id = "broken_strait";
    ScenarioDefinition scenario;
    check(content::load_match_scenario(setup, scenario).empty(), "the scenario loads");
    const content::ContentHash ours = content::match_content_hash(scenario);

    // The other peer's data has one price changed.
    content::ContentHash theirs{};
    {
        EditedData host;
        const std::string key = file_key("data/balance.json");
        std::string text = text_of("data/balance.json");
        const std::string field = "\"shipment_material_cost\": 300";
        check(text.find(field) != std::string::npos, "the price is there");
        text.replace(text.find(field), field.size(), "\"shipment_material_cost\": 301");
        host.edits = {{key, text}};
        const HeightfieldDefinition terrain = definition_source().heightfield(scenario.terrain_path);
        theirs = content::content_hash(content::read_definitions(definition_source()), scenario, &terrain);
    }
    check(theirs != ours, "their content hashes differently");

    for (const bool same : {false, true}) {
        LoopbackLink link;
        std::unique_ptr<Simulation> sim[2];
        std::unique_ptr<LockstepSession> session[2];
        for (int side = 0; side < 2; ++side) {
            sim[side] = std::make_unique<Simulation>();
            check(content::start_world(*sim[side], setup).empty(), "the world builds");
            test_access(*sim[side]).enable_ai(false);
            LockstepConfig config;
            config.local_player = static_cast<uint8_t>(side);
            config.player_mask = 0b011;
            config.input_delay_ticks = 3;
            config.hash_interval_ticks = 5;
            // build.map_hash is left zero: the content hash covers the map.
            config.identity.content_hash = side == 1 && !same ? theirs : ours;
            session[side] = std::make_unique<LockstepSession>(*sim[side], config);
            check(session[side]->add_peer(static_cast<uint8_t>(1 - side), link.end(side)) && session[side]->start(),
                  "starts");
        }
        const uint32_t before = sim[0]->simulation_tick();
        for (int i = 0; i < 20; ++i) {
            session[0]->advance();
            session[1]->advance();
            link.advance();
        }
        for (int side = 0; side < 2; ++side) {
            if (same) {
                check(session[side]->state() == SessionState::Running && sim[side]->simulation_tick() > before,
                      "the same content plays: " + session[side]->failure_reason());
            } else {
                check(session[side]->state() == SessionState::Refused &&
                          session[side]->failure_reason().find("content hash differs") != std::string::npos,
                      "other content is refused: " + session[side]->failure_reason());
                check(sim[side]->simulation_tick() == before, "before any tick runs");
            }
        }
    }
}
