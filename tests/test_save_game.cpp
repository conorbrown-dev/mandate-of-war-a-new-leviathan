// The saved-game container (S13): versioned, checked before anything is parsed, all or nothing.
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

#include "content/file_host_io.hpp"
#include "content/save_file.hpp"
#include "content/scenario_loader.hpp"
#include "simulation/save_game.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

void start_match(Simulation& s) {
    content::install_file_host_io();
    ScenarioDefinition definition;
    check(content::load_scenario("data/scenarios/broken_strait/scenario.json", definition).empty(), "scenario loads");
    definition.layout.present = false;
    check(s.build_world(definition).empty(), "world builds");
}

uint32_t le32(const std::vector<uint8_t>& b, size_t at) {
    return static_cast<uint32_t>(b[at]) | static_cast<uint32_t>(b[at + 1]) << 8 | static_cast<uint32_t>(b[at + 2]) << 16 |
           static_cast<uint32_t>(b[at + 3]) << 24;
}
}  // namespace

TEST(a_save_has_a_signature_a_version_and_the_tick_in_its_header) {
    Simulation s;
    start_match(s);
    for (int tick = 0; tick < 40; ++tick) s.step();
    const auto save = save_to_bytes(s);
    check(save.size() > 24 && save[0] == 'M' && save[1] == 'O' && save[2] == 'W' && save[3] == 'S', "the signature");
    check(le32(save, 4) == kSaveFormatVersion && kSaveFormatVersion == 25, "the version");
    check(le32(save, 8) == 40, "the tick");
}

TEST(the_same_match_always_saves_the_same_bytes) {
    Simulation a, b;
    start_match(a);
    start_match(b);
    for (int tick = 0; tick < 120; ++tick) { a.step(); b.step(); }
    check(save_to_bytes(a) == save_to_bytes(b), "two identical runs make identical save files");
}

TEST(a_save_loads_and_the_match_goes_on_as_if_it_had_not_stopped) {
    Simulation s;
    start_match(s);
    for (int tick = 0; tick < 150; ++tick) s.step();
    const auto save = save_to_bytes(s);
    Simulation loaded;
    const std::string problem = load_from_bytes(loaded, save);
    check(problem.empty(), problem.c_str());
    for (int tick = 0; tick < 100; ++tick) {
        s.step();
        loaded.step();
        check(s.full_state_hash() == loaded.full_state_hash(), "tick for tick the same");
    }
}

TEST(a_save_of_another_version_is_refused_and_names_both_versions) {
    Simulation s;
    start_match(s);
    auto save = save_to_bytes(s);
    for (const uint32_t other : {0u, 1u, 13u, kSaveFormatVersion + 1, 99u}) {   // 1 is the version before S14a
        auto changed = save;
        changed[4] = static_cast<uint8_t>(other);
        Simulation target;
        const std::string problem = load_from_bytes(target, changed);
        check(!problem.empty(), "refused");
        check(problem.find("version " + std::to_string(other)) != std::string::npos &&
                  problem.find("version " + std::to_string(kSaveFormatVersion)) != std::string::npos,
              "and the message says which version it is and which this build reads");
    }
}

TEST(a_file_that_is_not_a_save_or_is_damaged_is_refused_before_it_is_parsed) {
    Simulation s;
    start_match(s);
    for (int tick = 0; tick < 20; ++tick) s.step();
    const auto save = save_to_bytes(s);
    Simulation target;
    start_match(target);
    for (int tick = 0; tick < 5; ++tick) target.step();
    const auto before = save_to_bytes(target);

    check(!load_from_bytes(target, {}).empty() && !load_from_bytes(target, std::vector<uint8_t>(10, 0)).empty(), "too short for a header");
    auto wrong_signature = save;
    wrong_signature[0] = 'X';
    check(load_from_bytes(target, wrong_signature).find("signature") != std::string::npos, "wrong signature");
    auto truncated = save;
    truncated.resize(save.size() - 1);
    check(load_from_bytes(target, truncated).find("damaged") != std::string::npos, "a missing byte is a length mismatch");
    auto trailing = save;
    trailing.push_back(0);
    check(load_from_bytes(target, trailing).find("damaged") != std::string::npos, "an extra byte too");
    auto flipped = save;
    flipped[flipped.size() / 2] ^= 0x10;
    check(load_from_bytes(target, flipped).find("checksum") != std::string::npos, "a changed byte fails the checksum");
    auto wrong_tick = save;
    wrong_tick[8] ^= 1;
    check(load_from_bytes(target, wrong_tick).find("tick") != std::string::npos, "a header naming another tick than its state");
    check(save_to_bytes(target) == before, "and none of that touched the simulation");
}

TEST(a_save_file_is_written_whole_and_read_back) {
    Simulation s;
    start_match(s);
    for (int tick = 0; tick < 60; ++tick) s.step();
    const std::string path = temp_file("mow_test_save.mows");
    std::filesystem::remove(path);
    check(content::write_save_file(path, s).empty(), "written");
    check(!std::filesystem::exists(path + ".partial"), "no half-written file is left beside it");
    Simulation loaded;
    const std::string problem = content::read_save_file(path, loaded);
    check(problem.empty(), problem.c_str());
    check(loaded.full_state_hash() == s.full_state_hash(), "read back as the same match");
    check(!content::read_save_file(temp_file("mow_no_such_save.mows"), loaded).empty(), "a missing file is an error, not a crash");
    std::filesystem::remove(path);
}
