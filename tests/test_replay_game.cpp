// Replays (S13): record a match, play it back, and get the same state; tamper with it and get a
// desync that names the tick. The AI is not in the file, so this also proves it plays the same
// match again from the same start.
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

#include "content/file_host_io.hpp"
#include "content/match_replay.hpp"
#include "simulation/replay_file.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"
#include "fx.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

ReplaySetup setup() {
    ReplaySetup s;
    s.scenario_id = "broken_strait";
    s.map_size_km = 40;
    return s;
}

// A match with someone playing it: orders at three different ticks.
struct Played {
    Replay replay;
    size_t total_orders = 0;     // everything the simulation applied
    size_t ai_orders = 0;        // of which the AI's
};

Played play_and_record(uint32_t ticks) {
    content::install_file_host_io();
    Simulation s;
    const ReplaySetup start = setup();
    const std::string problem = content::start_world(s, start);
    check(problem.empty(), problem.c_str());
    content::ReplayRecording recording(start);
    const WorldSummary& world = s.world_summary();
    const auto player = static_cast<FactionId>(world.faction[0]);
    for (uint32_t tick = 0; tick < ticks; ++tick) {
        if (tick == 0) {
            s.issue_queue_unit_command(player, UnitType::ELITE_MAIN_BATTLE_TANK, fx(-12000.0f), fx(500.0f));
            s.issue_queue_unit_command(player, UnitType::ELITE_MAIN_BATTLE_TANK, fx(-12000.0f), fx(800.0f));
            s.issue_move_commands({world.engineer[0]}, player, fx(-12300.0f), fx(400.0f), fx(10.0f));
        }
        if (tick == 90) s.issue_queue_unit_command(player, UnitType::ELITE_MAIN_BATTLE_TANK, fx(-12000.0f), fx(1100.0f));
        if (tick == 240) s.issue_move_commands({world.engineer[0]}, player, fx(-12600.0f), fx(-300.0f), fx(10.0f));
        s.step();
        recording.tick_done(s);
    }
    Played result;
    result.replay = recording.finish(s);
    result.total_orders = s.command_log().size();
    for (const InputCommand& command : s.command_log()) {
        if (command.player_id == world.faction[1]) ++result.ai_orders;
    }
    return result;
}
}  // namespace

TEST(a_recorded_match_plays_back_to_the_same_state_at_every_checkpoint) {
    const Played played = play_and_record(520);
    check(played.replay.end_tick == 520 && played.replay.checkpoints.size() == 5, "five checkpoints (every 100 ticks) before the end");
    check(!played.replay.commands.empty(), "the player's orders are in it");
    check(played.ai_orders > 0, "the AI gave orders too (so leaving them out is something)");
    check(played.replay.commands.size() == played.total_orders - played.ai_orders, "and only the AI's were left out");

    Simulation again;
    const content::ReplayVerdict verdict = content::play_replay(played.replay, again);
    check(verdict.matched, verdict.message.c_str());
    check(again.command_log().size() == played.total_orders, "the replayed match applied every order the original did, the AI's included");
}

TEST(a_replay_survives_being_written_and_read) {
    const Played played = play_and_record(220);
    const auto bytes = replay_to_bytes(played.replay);
    Replay read;
    const std::string problem = replay_from_bytes(bytes, read);
    check(problem.empty(), problem.c_str());
    check(read.setup.scenario_id == "broken_strait" && read.setup.map_size_km == 40 && read.setup.ai_assault, "the setup");
    check(read.commands.size() == played.replay.commands.size() && read.end_tick == 220 && read.end_hash == played.replay.end_hash, "orders and end");
    check(read.checkpoints.size() == played.replay.checkpoints.size(), "checkpoints");
    check(replay_to_bytes(read) == bytes, "and writes back as the same bytes");
    Simulation again;
    check(content::play_replay(read, again).matched, "the one that was read plays back too");
    // Recording twice gives the same file.
    check(replay_to_bytes(play_and_record(220).replay) == bytes, "the same match records the same replay");
}

TEST(a_replay_that_has_been_tampered_with_desyncs_and_names_the_tick) {
    const Played played = play_and_record(420);

    Replay changed_order = played.replay;
    check(!changed_order.commands.empty(), "has orders");
    changed_order.commands.front().target_x = static_cast<int16_t>(changed_order.commands.front().target_x + 50);
    Simulation a;
    const auto changed = content::play_replay(changed_order, a);
    check(!changed.matched && changed.first_bad_tick >= 1 && changed.first_bad_tick <= 100 && changed.message.find("tick") != std::string::npos,
          "a changed order shows at the first checkpoint after it");

    Replay missing_order = played.replay;
    missing_order.commands.erase(missing_order.commands.begin());
    Simulation b;
    check(!content::play_replay(missing_order, b).matched, "a missing order desyncs");

    Replay wrong_end = played.replay;
    wrong_end.end_hash ^= 1;
    Simulation c;
    const auto ended = content::play_replay(wrong_end, c);
    check(!ended.matched && ended.first_bad_tick == 420, "a wrong end hash is found at the last tick");

    Replay another_style = played.replay;
    another_style.setup.ai_doctrine = "turtle";
    Simulation d;
    check(!content::play_replay(another_style, d).matched, "starting the AI in another style is a different match");
}

TEST(a_file_that_is_not_a_replay_or_is_damaged_is_refused) {
    const Played played = play_and_record(300);
    const auto good = replay_to_bytes(played.replay);
    Replay target;
    check(!replay_from_bytes({}, target).empty(), "empty");
    auto wrong_signature = good;
    wrong_signature[0] = 'X';
    check(replay_from_bytes(wrong_signature, target).find("signature") != std::string::npos, "wrong signature");
    for (const uint32_t other : {0u, 1u, 13u, 14u, 15u, 16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u, 24u, 25u, 26u, 27u, 28u, 29u, kReplayFormatVersion + 1, 77u}) {   // 1 is the version before S14a
        auto versioned = good;
        versioned[4] = static_cast<uint8_t>(other);
        const std::string problem = replay_from_bytes(versioned, target);
        check(problem.find("version " + std::to_string(other)) != std::string::npos &&
                  problem.find("version " + std::to_string(kReplayFormatVersion)) != std::string::npos,
              "another version is refused and both are named");
    }
    auto flipped = good;
    flipped[good.size() / 2] ^= 0x04;
    check(replay_from_bytes(flipped, target).find("checksum") != std::string::npos, "a changed byte fails the checksum");
    for (size_t length = 0; length < good.size(); ++length) {
        const std::vector<uint8_t> cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(length));
        check(!replay_from_bytes(cut, target).empty(), "every truncation is refused");
    }
    // Orders that run backwards in time are refused even with a valid checksum (a hand-built file).
    Replay backwards = played.replay;
    check(backwards.commands.size() >= 2, "has at least two orders");
    std::swap(backwards.commands.front(), backwards.commands.back());
    if (backwards.commands.front().tick_id != backwards.commands.back().tick_id) {
        check(replay_from_bytes(replay_to_bytes(backwards), target).find("out of order") != std::string::npos, "orders out of order");
    }
}

TEST(a_replay_file_is_written_whole_and_plays_back_when_read) {
    const Played played = play_and_record(220);
    const std::string path = temp_file("mow_test_replay.mowr");
    std::filesystem::remove(path);
    check(content::write_replay_file(path, played.replay).empty(), "written");
    check(!std::filesystem::exists(path + ".partial"), "no half-written file beside it");
    Replay read;
    const std::string problem = content::read_replay_file(path, read);
    check(problem.empty(), problem.c_str());
    Simulation again;
    check(content::play_replay(read, again).matched, "the replay read from disk plays back");
    check(!content::read_replay_file(temp_file("mow_no_such_replay.mowr"), read).empty(), "a missing file is an error");
    std::filesystem::remove(path);
}
