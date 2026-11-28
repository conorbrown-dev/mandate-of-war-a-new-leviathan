// Mutation tests for every reader of bytes that may come from somebody else (S27): saved games,
// replay files, command decoding and what the simulation does with a decoded command, the mow_net
// lockstep messages, and the older network and replay readers the build still has.
//
// The damage is made by the project's seeded generator, so every run makes the same inputs. Each
// input must be refused or accepted cleanly: no crash, no hang, no allocation out of proportion,
// and never a simulation left half loaded. A containers' checksum would stop random damage before
// it reached the parser, so most inputs are sealed again with a checksum that matches: what a
// hand-made file would do.
//
// This is its own program because it watches every allocation (not under AddressSanitizer, which
// brings its own allocator and its own limits). Run the sanitizer builds too: an input that reads
// or writes where it should not may well pass here. To find which input crashed, run
//     mow_reader_mutation_tests --trace
// (with --only <part of a test's name> to run one test),
// and to hunt further than the inputs the test always makes, give it other seeds:
//     mow_reader_mutation_tests --explore 7
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <new>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include "content/file_host_io.hpp"
#include "ecs/components/aircraft.hpp"
#include "ecs/components/weapon.hpp"
#include "content/match_replay.hpp"
#include "fx.hpp"
#include "mow/net/lockstep.hpp"
#include "mow/net/loopback.hpp"
#include "mow/net/wire.hpp"
#include "mow/sim/hash.hpp"
#include "mow/sim/rng.hpp"
#include "network/discovery.hpp"
#include "network/portable_snapshot.hpp"
#include "network/serializer.hpp"
#include "replay/replay_reader.hpp"
#include "replay/replay_writer.hpp"
#include "simulation/replay_file.hpp"
#include "simulation/save_game.hpp"
#include "simulation/simulation.hpp"
#include "test_framework.hpp"

#if defined(__SANITIZE_ADDRESS__)
#define MOW_WATCH_ALLOCATIONS 0
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define MOW_WATCH_ALLOCATIONS 0
#endif
#endif
#ifndef MOW_WATCH_ALLOCATIONS
#define MOW_WATCH_ALLOCATIONS 1
#endif

using namespace rts;

// ---------------------------------------------------------------------------- watching

namespace {

// What one input may ask for: no single block beyond this, and no more than this in all. A save of
// the 40 km map is a few megabytes, and loading one reads it into a scratch simulation first.
constexpr std::size_t kLargestBlock = 64u * 1024u * 1024u;
constexpr std::size_t kMostInAll = 1024u * 1024u * 1024u;

bool watching = false;
std::size_t largest_block = 0;
std::size_t bytes_in_all = 0;

}  // namespace

#if MOW_WATCH_ALLOCATIONS
void* operator new(std::size_t size) {
    if (watching) {
        largest_block = std::max(largest_block, size);
        bytes_in_all += size;
        // Past a limit the allocation fails, so a runaway loop stops instead of taking the machine.
        if (size > kLargestBlock || bytes_in_all > kMostInAll) throw std::bad_alloc();
    }
    if (void* memory = std::malloc(size ? size : 1)) return memory;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
#endif

namespace {

using Bytes = std::vector<std::uint8_t>;
using mow::sim::Pcg32;

bool trace = false;
std::uint64_t explore = 0;   // --explore N: other inputs than the ones the test always makes

Pcg32 generator(std::uint64_t seed, std::uint64_t stream) { return Pcg32(seed + explore * 1000003u, stream); }
std::string current_input = "(none)";
std::atomic<std::uint64_t> heartbeat{0};

void check(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error(reason + " [input: " + current_input + "]");
}

// Runs one input under watch. Anything thrown out of a reader is a failure: a reader says no by
// returning.
void input(const std::string& name, const std::function<void()>& body) {
    current_input = name;
    ++heartbeat;
    if (trace) std::cerr << "input " << name << std::endl;
    largest_block = 0;
    bytes_in_all = 0;
    watching = true;
    try {
        body();
    } catch (const std::bad_alloc&) {
        watching = false;
        throw std::runtime_error("an input made the reader ask for too much memory (largest block " +
                                 std::to_string(largest_block) + ", in all " + std::to_string(bytes_in_all) + ") [input: " + name + "]");
    } catch (const std::exception& error) {
        watching = false;
        throw std::runtime_error(std::string("an input threw: ") + error.what() + " [input: " + name + "]");
    }
    watching = false;
}

std::uint64_t fnv(std::span<const std::uint8_t> bytes) {
    mow::sim::Fnv1a64 hash;
    hash.bytes(bytes);
    return hash.digest();
}

void put_le(Bytes& bytes, std::size_t at, std::uint64_t value, int width) {
    for (int i = 0; i < width && at + static_cast<std::size_t>(i) < bytes.size(); ++i) {
        bytes[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(value >> (8 * i));
    }
}

// The values that break readers: lengths and counts far past the end, signs and edges.
constexpr std::uint64_t kHostile[] = {0xFFFFFFFFFFFFFFFFull, 0x7FFFFFFFFFFFFFFFull, 0x8000000000000000ull, 0xFFFFFFFFull,
                                      0x7FFFFFFFull, 0x80000000ull, 0x40000000ull, 0x00FFFFFFull, 0x00100000ull, 0xFFFFull,
                                      0x8000ull, 0x0101ull, 0xFFull, 0x80ull, 0x7Full, 3ull, 0ull};

struct Tally {
    int refused = 0;
    int accepted = 0;
};

void report(const char* what, const Tally& tally) {
    std::cout << "    " << what << ": " << tally.refused << " refused, " << tally.accepted << " accepted\n";
}

ReplaySetup broken_strait(std::uint64_t seed) {
    ReplaySetup setup;
    setup.scenario_id = "broken_strait";
    setup.map_size_km = 40;
    setup.has_seed = true;
    setup.seed = seed;
    return setup;
}

// A match with something in every part of its state: orders to the player's side for building,
// transport by road and sea, fuel, a paradrop, recon, roads, power and the control-point rule,
// while the AI plays the other side.
void busy_match(Simulation& s, int ticks) {
    content::install_file_host_io();
    const std::string problem = content::start_world(s, broken_strait(99));
    if (!problem.empty()) throw std::runtime_error(problem);
    const WorldSummary& world = s.world_summary();
    const auto player = static_cast<FactionId>(world.faction[0]);
    s.set_reinforcement_resources(player, Amount::from_int(100000), Amount::from_int(1500));
    if (!s.begin_control_point_battle({{fx(-12600.0f), fx(600.0f), fx(60.0f)}}, player, static_cast<FactionId>(world.faction[1]), 400)) {
        throw std::runtime_error("the control-point rule was refused");
    }
    const auto tank = static_cast<EntityId>(s.create_unit_with_type(fx(-12100.0f), fx(4300.0f), UnitType::ELITE_MAIN_BATTLE_TANK, player));
    const auto second = static_cast<EntityId>(s.create_unit_with_type(fx(-10600.0f), fx(-3300.0f), UnitType::ELITE_MAIN_BATTLE_TANK, player));
    s.create_unit_with_type(fx(-12400.0f), fx(300.0f), UnitType::ELITE_T1_VTOL, player);
    for (int tick = 0; tick < ticks; ++tick) {
        switch (tick) {
            case 1: s.issue_engineer_build_command(world.engineer[0], player, 102, fx(-12500.0f), fx(900.0f)); break;
            case 2: s.issue_ground_transport_command(player, UnitType::ELITE_MAIN_BATTLE_TANK, Simulation::GroundTransport::ROAD); break;
            case 3: s.issue_sea_delivery_command(player, UnitType::ELITE_ANTI_AIR, 0); break;
            case 4: s.issue_fuel_shipment_command(player, true); break;
            case 5: s.issue_power_command(tank, player, Simulation::PowerOrder::CAPTURE_LINE, 101); break;
            case 6: s.issue_harvest_commands({second}, player, fx(-10500.0f), fx(-3500.0f)); break;
            case 7: s.issue_queue_road_command(world.engineer[0], player, fx(-12900.0f), fx(600.0f), fx(-12900.0f), fx(1100.0f)); break;
            case 8: s.issue_queue_unit_command(player, static_cast<UnitType>(14), fx(-12300.0f), fx(600.0f)); break;
            case 9: s.issue_paradrop_command(player, static_cast<UnitType>(13), fx(-12400.0f), fx(500.0f), 2); break;
            case 10: s.issue_naval_command(player, UnitType::ELITE_PATROL_BOAT); break;
            case 60: s.issue_move_commands({tank, second}, player, fx(-12600.0f), fx(600.0f), fx(12.0f)); break;
            case 61: s.issue_move_commands({tank}, player, fx(-12700.0f), fx(900.0f), fx(12.0f), true); break;
            default: break;
        }
        s.step();
    }
}

}  // namespace

// ---------------------------------------------------------------------------- saved games

namespace {

constexpr std::size_t kSaveHeader = 28;   // signature, version, tick, length, checksum

// Makes the header agree with whatever state bytes follow it.
Bytes seal_save(Bytes save) {
    if (save.size() < kSaveHeader) return save;
    const std::span<const std::uint8_t> state(save.data() + kSaveHeader, save.size() - kSaveHeader);
    const std::uint64_t checksum = fnv(state);
    if (state.size() >= 4) std::memcpy(save.data() + 8, state.data(), 4);   // the tick, as the state has it
    put_le(save, 12, state.size(), 8);
    put_le(save, 20, checksum, 8);
    return save;
}

// Where in the state the sections stand that are not big grids: those get most of the damage.
struct Regions {
    std::vector<std::pair<std::size_t, std::size_t>> spans;   // [from, to) in the container
    std::size_t pick(Pcg32& random, std::size_t size) const {
        const std::uint32_t which = random.bounded(static_cast<std::uint32_t>(spans.size() + 1));
        if (which == spans.size()) return random.bounded(static_cast<std::uint32_t>(size));
        const auto [from, to] = spans[which];
        return from + random.bounded(static_cast<std::uint32_t>(to - from));
    }
};

std::size_t offset_of(const Bytes& whole, const Bytes& part) {
    const auto found = std::search(whole.begin(), whole.end(), part.begin(), part.end());
    if (found == whole.end()) throw std::runtime_error("a section of the save could not be found in it");
    return static_cast<std::size_t>(found - whole.begin());
}

template<typename Section>
Bytes written(const Section& section) {
    mow::sim::ByteWriter out;
    section.write(out);
    return out.data();
}

Regions regions_of(Simulation& s, const Bytes& save) {
    Regions regions;
    const std::size_t size = save.size();
    const Bytes terrain = written(s.terrain());
    const std::size_t terrain_at = offset_of(save, terrain);
    const std::size_t grids_at = offset_of(save, written(s.pathfinding()));
    const std::size_t head = std::min<std::size_t>(terrain_at, size);
    regions.spans.push_back({kSaveHeader, kSaveHeader + 600});                            // clock, switches, entities
    regions.spans.push_back({kSaveHeader, head});                                         // orders, transport, managers
    regions.spans.push_back({head > 20000 ? head - 20000 : kSaveHeader, head});           // AI memory and standing orders
    regions.spans.push_back({terrain_at, terrain_at + 128});                              // the terrain's own header
    regions.spans.push_back({terrain_at + terrain.size(), grids_at});                     // roads to logistics
    regions.spans.push_back({grids_at, grids_at + 64});                                   // a grid's own header
    regions.spans.push_back({size - 60000, size});                                        // sight, then components
    regions.spans.push_back({size - 6000, size});                                         // components
    return regions;
}

// A target with a match in it, so that "changes nothing" means something, and small, so that its
// hash is quick to take.
struct Target {
    std::unique_ptr<Simulation> world;
    std::uint64_t hash = 0;
    Target() { reset(); }
    void reset() {
        world = std::make_unique<Simulation>();
        world->start();
        world->create_unit_with_type(Fixed::from_int(5), Fixed::from_int(5), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION);
        for (int i = 0; i < 3; ++i) world->step();
        hash = world->full_state_hash();
    }
};

void try_save(const std::string& name, const Bytes& bytes, Target& target, Tally& tally) {
    input(name, [&] {
        const std::string problem = load_from_bytes(*target.world, bytes);
        if (!problem.empty()) {
            ++tally.refused;
            check(target.world->full_state_hash() == target.hash, "a refused save changed the simulation it was loaded into");
            return;
        }
        ++tally.accepted;
        // Accepted: the whole of it was taken (the loader checks the state hashes to the bytes), and
        // it must be a match that can be played on and saved again.
        Simulation& loaded = *target.world;
        // One exception to the second: a file whose next entity id is at the very limit a save may
        // name loads and plays, and the first new thing takes it past the limit, so its own save is
        // then refused. Any limit has that edge; a match is a million ids short of it.
        const bool at_the_id_limit = (loaded.entity_epoch() >> 32) + 4096 > kMostEntityIds;
        for (int tick = 0; tick < 25; ++tick) loaded.step();
        if (!at_the_id_limit) {
            Simulation again;
            const std::string round = load_from_bytes(again, save_to_bytes(loaded));
            check(round.empty(), "a match accepted from a damaged save makes a save that is refused: " + round);
        }
        watching = false;
        target.reset();
    });
}

}  // namespace

TEST(damaged_saved_games_are_refused_or_loaded_whole) {
    Simulation source;
    busy_match(source, 300);
    const Bytes good = save_to_bytes(source);
    check(seal_save(good) == good, "sealing an undamaged save changes nothing");
    const Regions regions = regions_of(source, good);
    Target target;
    Pcg32 random = generator(0x5A7E, 3);

    // Cut short: every length of the header and some of the state, as it is and sealed again.
    Tally cut;
    std::vector<std::size_t> lengths;
    for (std::size_t length = 0; length < 64; ++length) lengths.push_back(length);
    for (std::size_t back = 1; back <= 40; back += 3) lengths.push_back(good.size() - back);
    // (Every place picked is short of the whole: an offset in the save, as the regions give them.)
    for (int k = 0; k < 60; ++k) lengths.push_back(regions.pick(random, good.size()));
    for (const std::size_t length : lengths) {
        check(length < good.size(), "a cut is short of the whole save");
        const Bytes shortened(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(length));
        try_save("save cut to " + std::to_string(length), shortened, target, cut);
        try_save("sealed save cut to " + std::to_string(length), seal_save(shortened), target, cut);
        check(cut.accepted == 0, "a save cut to " + std::to_string(length) + " bytes was accepted");
    }
    report("truncated saves", cut);

    // One to three bits flipped.
    Tally flipped;
    for (int trial = 0; trial < 220; ++trial) {
        Bytes bytes = good;
        for (std::uint32_t i = 0, n = 1 + random.bounded(3); i < n; ++i) {
            const std::size_t at = std::max(kSaveHeader, regions.pick(random, bytes.size()));
            bytes[at] ^= static_cast<std::uint8_t>(1u << random.bounded(8));
        }
        try_save("save flip trial " + std::to_string(trial), seal_save(bytes), target, flipped);
    }
    report("bit flips", flipped);

    // Large lengths and counts, and edge values, written over fields of every width.
    Tally large;
    for (int trial = 0; trial < 520; ++trial) {
        Bytes bytes = good;
        const int widths[] = {1, 2, 4, 4, 4, 8};
        const int width = widths[random.bounded(6)];
        const std::size_t at = std::max(kSaveHeader, regions.pick(random, bytes.size()));
        const std::uint64_t value = kHostile[random.bounded(static_cast<std::uint32_t>(std::size(kHostile)))];
        put_le(bytes, at, value, width);
        if (bytes == good) continue;
        try_save("save trial " + std::to_string(trial) + ": " + std::to_string(width) + " bytes at " + std::to_string(at) +
                     " := " + std::to_string(value),
                 seal_save(bytes), target, large);
    }
    report("large and edge values", large);

    // Damage that is not sealed is stopped by the container; noise too.
    Tally unsealed;
    for (int trial = 0; trial < 60; ++trial) {
        Bytes bytes = good;
        if (trial % 2 == 0) {
            bytes[random.bounded(static_cast<std::uint32_t>(bytes.size()))] ^= 0x20;
        } else {
            bytes.resize(random.bounded(4000));
            for (auto& byte : bytes) byte = static_cast<std::uint8_t>(random.next());
        }
        try_save("unsealed save trial " + std::to_string(trial), bytes, target, unsealed);
    }
    check(unsealed.accepted == 0, "damage without a matching checksum was accepted");
    report("unsealed damage and noise", unsealed);
    check(flipped.accepted + large.accepted > 0 && flipped.refused + large.refused > 0,
          "both outcomes happened, so both were checked");
}

// ---------------------------------------------------------------------------- saves that cannot be so

// Each of these is a save that arrived as it was made (its checksum is right) and says something no
// match can be in. Before the reader looked, each was accepted, and then threw, read outside a table,
// asked for hundreds of megabytes or more, or made a match that could not be saved again.
namespace {

void must_be_refused(const std::string& what, const Bytes& save) {
    Target target;
    input(what, [&] {
        const std::string problem = load_from_bytes(*target.world, save);
        check(!problem.empty(), "the save was accepted: " + what);
        check(target.world->full_state_hash() == target.hash, "the refused save changed the simulation it was loaded into");
    });
}

std::uint64_t get_le(const Bytes& bytes, std::size_t at, int width) {
    std::uint64_t value = 0;
    for (int i = 0; i < width; ++i) value |= static_cast<std::uint64_t>(bytes.at(at + static_cast<std::size_t>(i))) << (8 * i);
    return value;
}

// A copy of the save with one field changed, after checking the field really stands there.
Bytes with_field(const Bytes& save, std::size_t at, int width, std::uint64_t was, std::uint64_t now) {
    const std::uint64_t mask = width == 8 ? ~0ull : (1ull << (8 * width)) - 1;
    check(get_le(save, at, width) == (was & mask), "the field the test changes is not where it looks for it");
    Bytes changed = save;
    put_le(changed, at, now, width);
    return seal_save(changed);
}

// Offsets from the start of the state (write_full_state's first fields).
constexpr std::size_t kWorldWidthAt = kSaveHeader + 4 + 4 + 4 + 1;                 // tick, three bytes, scale, one byte
constexpr std::size_t kEntityAllocatorAt = kWorldWidthAt + 16;                     // recycle, next id, live count, live ids
constexpr std::size_t kNextIdAt = kEntityAllocatorAt + 1;
constexpr std::size_t kLiveIdsAt = kNextIdAt + 8;

}  // namespace

TEST(a_save_of_a_theatre_no_map_has_is_refused_before_anything_is_made_for_it) {
    Simulation source;
    busy_match(source, 30);
    const Bytes good = save_to_bytes(source);
    const auto metres = [](std::int64_t value) { return static_cast<std::uint64_t>(Fixed::from_int(value).raw()); };
    for (const std::int64_t width : {std::int64_t{100000000}, std::int64_t{kLargestTheaterKm} * 1000 + 1, std::int64_t{-1}}) {
        must_be_refused("a theatre " + std::to_string(width) + " m wide",
                        with_field(good, kWorldWidthAt, 8, metres(40000), metres(width)));
        must_be_refused("a theatre " + std::to_string(width) + " m high",
                        with_field(good, kWorldWidthAt + 8, 8, metres(40000), metres(width)));
    }
}

TEST(a_save_with_entity_ids_no_match_hands_out_is_refused) {
    Simulation source;
    busy_match(source, 30);
    const Bytes good = save_to_bytes(source);
    const std::uint64_t next = source.entity_epoch() >> 32;
    must_be_refused("a next id of four thousand million", with_field(good, kNextIdAt, 4, next, 0xFFFFFFF0u));
    const std::uint64_t first = get_le(good, kLiveIdsAt, 4), second = get_le(good, kLiveIdsAt + 4, 4);
    must_be_refused("two live entities with one id", with_field(good, kLiveIdsAt + 4, 4, second, first));
    must_be_refused("a live id the allocator never gave", with_field(good, kLiveIdsAt + 4, 4, second, next + 5));

    // The index of places is a table by id: the last entry's id is the section's last twenty bytes but sixteen.
    const Bytes grid = written(source.spatial_grid());
    const std::size_t last_id_at = offset_of(good, grid) + grid.size() - 20;
    // Sixteen million made a table of hundreds of megabytes; two million, one of a hundred.
    for (const std::uint32_t far : {(1u << 24) - 1, (1u << 21) - 1}) {
        must_be_refused("a place for entity " + std::to_string(far), with_field(good, last_id_at, 4, get_le(good, last_id_at, 4), far));
    }
}

TEST(a_save_with_a_power_line_to_nowhere_is_refused) {
    Simulation source;
    busy_match(source, 30);
    const Bytes good = save_to_bytes(source);
    const PowerGrid& grid = source.power_grid();
    check(!grid.nodes().empty() && !grid.lines().empty(), "the match has a grid");
    const std::size_t section = offset_of(good, written(grid));
    // The nodes (45 bytes each), the count of lines, then the first line's key, id and two ends.
    const std::size_t line_at = section + 4 + 45 * grid.nodes().size() + 4;
    const PowerLine& line = grid.lines().begin()->second;
    must_be_refused("a line from a node that is not there", with_field(good, line_at + 8, 4, line.from, 0x7FFF));
    must_be_refused("a line to a node that is not there", with_field(good, line_at + 12, 4, line.to, 0x7FFF));
    // And one with no route: its points taken out, and the count of them set to none.
    const std::size_t points_at = line_at + 16 + 1 + 4 + 1;
    Bytes empty = with_field(good, points_at, 4, line.path.size(), 0);
    empty.erase(empty.begin() + static_cast<std::ptrdiff_t>(points_at + 4),
                empty.begin() + static_cast<std::ptrdiff_t>(points_at + 4 + 16 * line.path.size()));
    must_be_refused("a line with no route", seal_save(empty));
}

// The cost of crossing a cell is what the way to anywhere is added up from, and the setter keeps it
// from a quarter to four. A negative one is a way that gets shorter every time round: the search
// never ended, and its list of cells to try grew until there was no memory left.
TEST(a_save_with_a_cost_of_crossing_the_setter_never_gives_is_refused) {
    Simulation source;
    busy_match(source, 30);
    const Bytes good = save_to_bytes(source);
    const Bytes grid = written(source.pathfinding());
    // Width, height, cell and origin, the count of cells, the walkable bits, the count of costs.
    const std::size_t cells = static_cast<std::size_t>(get_le(grid, 32, 4));
    const std::size_t first_cost_at = offset_of(good, grid) + 36 + (cells + 7) / 8 + 4;
    const auto raw = [](Fixed value) { return static_cast<std::uint64_t>(value.raw()); };
    const std::uint64_t was = get_le(good, first_cost_at, 8);
    for (const Fixed cost : {Fixed::from_int(-1), Fixed::zero(), Fixed::from_ratio(1, 5), Fixed::from_int(5), Fixed::from_int(1000000)}) {
        must_be_refused("a cost of " + std::to_string(cost.raw()) + " raw", with_field(good, first_cost_at, 8, was, raw(cost)));
    }
    // A grid with no costs at all would be written to past its end by the next road.
    Bytes none = with_field(good, first_cost_at - 4, 4, cells, 0);
    none.erase(none.begin() + static_cast<std::ptrdiff_t>(first_cost_at),
               none.begin() + static_cast<std::ptrdiff_t>(first_cost_at + 8 * cells));
    must_be_refused("a grid with no costs", seal_save(none));
    // The setter's own limits are read.
    for (const Fixed cost : {Fixed::from_ratio(1, 4), Fixed::from_int(4)}) {
        Simulation loaded;
        input("a cost at a limit", [&] {
            const std::string problem = load_from_bytes(loaded, with_field(good, first_cost_at, 8, was, raw(cost)));
            check(problem.empty(), problem);
        });
    }
}

TEST(a_save_with_an_unfinished_road_whose_work_is_all_done_is_refused) {
    Simulation source;
    busy_match(source, 30);
    const Bytes good = save_to_bytes(source);
    std::size_t at = offset_of(good, written(source.road_network())) + 8;   // next id, count
    for (const RoadSegment& road : source.road_network().segments()) {
        // id, engineer, owner, five lengths; then done, total, the joined ids and the finished flag.
        const std::size_t done_at = at + 4 + 4 + 1 + 40;
        if (!road.completed && road.total_ticks != 0) {
            // Taken as it was, the next tick counted past the total, which the reader refuses.
            must_be_refused("an unfinished road with all its work done",
                            with_field(good, done_at, 4, road.done_ticks, road.total_ticks));
            return;
        }
        at = done_at + 4 + 4 + 4 + 4 * road.connected_segments.size() + 1;
    }
    check(false, "the match has no road under construction");
}

TEST(a_save_with_an_attack_order_and_no_shot_for_it_loads_and_plays_on) {
    Simulation source;
    busy_match(source, 30);
    CombatState& combat = source.combat_manager().state();
    int ordered = 0;
    for (const EntityId id : source.get_entity_list()) {
        const auto* weapon = source.component_manager().get_component<Weapon>(id);
        if (!weapon || weapon->damage <= Amount::zero() || source.component_manager().get_component<Aircraft>(id)) continue;
        combat.pending_fire.erase(id);
        combat.explicit_attack_targets.insert(id);   // combat looked the shot up, and threw
        ++ordered;
    }
    check(ordered > 0, "something in the match has a weapon");
    const Bytes save = save_to_bytes(source);
    input("ordered shooters with no shot", [&] {
        Simulation loaded;
        const std::string problem = load_from_bytes(loaded, save);
        check(problem.empty(), problem);
        for (int tick = 0; tick < 100; ++tick) loaded.step();   // past every first-shot delay
    });
}

TEST(a_save_that_names_a_side_there_is_not_is_refused) {
    const auto no_side = static_cast<FactionId>(200);
    const auto refused_after = [&](const std::string& what, const std::function<void(Simulation&)>& spoil) {
        Simulation source;
        busy_match(source, 30);
        spoil(source);
        must_be_refused(what, save_to_bytes(source));
    };
    // The sight maps hold one table a side and are asked by the AI's own number: outside them.
    refused_after("an AI of no side", [&](Simulation& s) { s.ai_manager().state().faction_id = no_side; });
    refused_after("a shell of no side", [&](Simulation& s) {
        Projectile shell{};
        shell.faction_id = no_side;
        s.combat_manager().projectile_manager().state().projectiles.push_back(shell);
    });
    refused_after("a job for no side", [&](Simulation& s) {
        for (auto& [id, line] : s.production_manager().state().production_lines) {
            if (!line.queue.empty()) {
                line.queue.front().faction_id = no_side;
                return;
            }
        }
        check(false, "no job is queued");
    });
    refused_after("a finished building of no side", [&](Simulation& s) {
        CompletedConstruction done{};
        done.faction_id = no_side;
        s.production_manager().state().completed_constructions.push_back(done);
    });
    refused_after("a production line of no side", [&](Simulation& s) { s.production_manager().state().faction_production_lines[no_side] = 1; });
    refused_after("unit places for no side", [&](Simulation& s) { s.production_manager().state().unit_slots[no_side] = 1; });
}

// Several holders are whole numbers, -1 for nobody, and become a side where they are used: a held
// port gives its owner's number to the target that stands for it, and that match could not be saved.
TEST(a_save_whose_holder_is_neither_a_side_nor_nobody_is_refused) {
    const auto refused_after = [](const std::string& what, const std::function<void(Simulation&)>& spoil) {
        Simulation source;
        busy_match(source, 30);
        spoil(source);
        must_be_refused(what, save_to_bytes(source));
    };
    for (const int nobody_at_all : {-2, 3, 65535}) {
        const std::string value = std::to_string(nobody_at_all);
        refused_after("a port held by " + value, [&](Simulation& s) {
            s.port_network().mutable_port(s.port_network().ports().begin()->first)->owner = nobody_at_all;
        });
        refused_after("a port claimed by " + value, [&](Simulation& s) {
            s.port_network().mutable_port(s.port_network().ports().begin()->first)->claimant = nobody_at_all;
        });
        refused_after("a delivery rule for " + value, [&](Simulation& s) {
            DeliveryRule rule = s.delivery_rule();
            rule.faction = nobody_at_all;
            s.set_delivery_rule(rule);
        });
        refused_after("a world with a side numbered " + value, [&](Simulation& s) {
            WorldSummary world = s.world_summary();
            world.faction[1] = nobody_at_all;
            s.record_world_summary(world);
        });
    }
    // The grid has no way in from outside, so its bytes are changed: a node is 45 bytes, its owner
    // after its key, id, kind and place; a line's owner follows its key, id, two ends and kind.
    Simulation source;
    busy_match(source, 30);
    const Bytes good = save_to_bytes(source);
    const PowerGrid& grid = source.power_grid();
    const std::size_t section = offset_of(good, written(grid));
    const auto as_bytes = [](int value) { return static_cast<std::uint64_t>(static_cast<std::uint32_t>(value)); };
    must_be_refused("a station held by 9",
                    with_field(good, section + 4 + 4 + 4 + 1 + 16, 4, as_bytes(grid.nodes().begin()->second.owner), 9));
    const std::size_t line_at = section + 4 + 45 * grid.nodes().size() + 4;
    const PowerLine& line = grid.lines().begin()->second;
    must_be_refused("a power line held by 9", with_field(good, line_at + 17, 4, as_bytes(line.owner), 9));
    const std::size_t repairer_at = line_at + 17 + 4 + 1 + 4 + 16 * line.path.size() + 8 * 3 + 4;
    must_be_refused("a power line repaired by 9", with_field(good, repairer_at, 4, as_bytes(line.repair_faction), 9));
}

// A kind read from a file is one of those there are. A site of an unknown kind had no store to put
// what was taken from it in, and taking from it read through a null pointer.
TEST(a_save_with_a_kind_of_thing_there_is_not_is_refused) {
    const auto refused_after = [](const std::string& what, const std::function<void(Simulation&)>& spoil) {
        Simulation source;
        busy_match(source, 30);
        spoil(source);
        must_be_refused(what, save_to_bytes(source));
    };
    refused_after("a site of an unknown kind", [](Simulation& s) {
        auto& nodes = s.production_manager().state().resource_nodes;
        check(!nodes.empty(), "there are sites");
        for (auto& [id, node] : nodes) node.type = static_cast<ResourceNode::Type>(2);
    });
    refused_after("a job of an unknown kind", [](Simulation& s) {
        for (auto& [id, line] : s.production_manager().state().production_lines) {
            if (!line.queue.empty()) {
                line.queue.front().type = static_cast<ConstructionQueueEntry::Type>(2);
                return;
            }
        }
        check(false, "no job is queued");
    });
    refused_after("a transport in an unknown state", [](Simulation& s) {
        Transport transport{};
        transport.state = static_cast<Transport::State>(4);
        s.production_manager().state().transports[1] = transport;
    });
    refused_after("an AI style with an unknown unit preference", [](Simulation& s) {
        s.ai_manager().state().doctrine.unit_preference = static_cast<AIDoctrine::UnitPreference>(3);
    });
}

// Sight lines compare slopes by multiplying a height by a distance in 64 bits, which holds for
// ground and eyes kilometres high. A save with either thousands of kilometres high overflowed it
// (UndefinedBehaviorSanitizer found it; a plain build only saw wrong).
TEST(a_save_with_ground_or_an_eye_higher_than_any_is_refused) {
    Simulation source;
    busy_match(source, 30);
    const WorldSummary& world = source.world_summary();
    const auto player = static_cast<FactionId>(world.faction[0]);
    const Fixed site_x = fx(-12500.0f), site_y = fx(3000.0f);
    check(source.queue_structure(source.production_manager().faction_line(player), player, 0, site_x, site_y), "a site is claimed");
    // Ground that has changed since the sight maps last looked: they then keep their own heights.
    check(source.terrain().flatten_rect(fx(-12500.0f), fx(0.0f), fx(400.0f), fx(400.0f), fx(250.0f)), "the ground changes");
    const Bytes good = save_to_bytes(source);
    const auto raw = [](Fixed value) { return static_cast<std::uint64_t>(value.raw()); };
    const auto bad_heights = {Fixed::from_int(5000000), Fixed::from_int(-5000000), VisionMap::highest_ground() + Fixed::one()};

    // The terrain: its width, height, revision and count of heights, then the heights.
    const Bytes terrain = written(source.terrain());
    const std::size_t ground_at = offset_of(good, terrain) + 24;

    // The older heights of the sight maps are the last thing before the components.
    mow::sim::ByteWriter kept;
    source.vision_map().write_heights(kept);
    const std::size_t seen_at = offset_of(good, kept.data()) + 4;

    // The command post's own source of sight: its side, place, reach and eye.
    const auto& observers = balance_rules().structures.observers;
    mow::sim::ByteWriter post;
    post.i64(source.get_unit_x(world.base[0]).raw());
    post.i64(source.get_unit_y(world.base[0]).raw());
    post.i64(observers.command_post_view_range.raw());
    const std::size_t eye_at = offset_of(good, post.data()) + post.size();

    // The claim on the site: its place and half its footprint, then the height it will be levelled to.
    const StructureSiteRules rules = structure_site_rules(0);
    mow::sim::ByteWriter claim;
    for (const Fixed value : {site_x, site_y, rules.footprint_x / Fixed::from_int(2), rules.footprint_y / Fixed::from_int(2)}) claim.i64(value.raw());
    const std::size_t pad_at = offset_of(good, claim.data()) + claim.size();

    for (const Fixed height : bad_heights) {
        const std::string metres = std::to_string(height.round_int()) + " m";
        must_be_refused("ground at " + metres, with_field(good, ground_at, 8, get_le(good, ground_at, 8), raw(height)));
        must_be_refused("ground the sight maps remember at " + metres, with_field(good, seen_at, 8, get_le(good, seen_at, 8), raw(height)));
        must_be_refused("a command post's eye at " + metres, with_field(good, eye_at, 8, raw(observers.command_post_eye_height), raw(height)));
        must_be_refused("a site to be levelled at " + metres, with_field(good, pad_at, 8, get_le(good, pad_at, 8), raw(height)));
    }
}

// Finishing a road walks it in half cells and widens it by its width in cells, so the three numbers
// decide how long one tick takes: a road a billion kilometres long, or cells of a sixty-thousandth
// of a metre, and the tick that finishes it does not come back.
TEST(a_save_with_a_road_or_a_cell_no_match_has_is_refused) {
    Simulation source;
    busy_match(source, 30);
    const Bytes good = save_to_bytes(source);
    check(!source.road_network().segments().empty(), "there are roads");
    const RoadSegment& road = source.road_network().segments().front();
    // next id, count, then the first road's id, engineer and owner, its two ends and its width.
    const std::size_t ends_at = offset_of(good, written(source.road_network())) + 8 + 4 + 4 + 1;
    const auto raw = [](Fixed value) { return static_cast<std::uint64_t>(value.raw()); };
    const auto metres = [](std::int64_t value) { return Fixed::from_int(value); };
    must_be_refused("a road to a billion kilometres off", with_field(good, ends_at + 16, 8, raw(road.end_x), raw(metres(1000000000000))));
    must_be_refused("a road from off any map", with_field(good, ends_at, 8, raw(road.start_x), raw(metres(-200001))));
    Bytes longer = with_field(good, ends_at, 8, raw(road.start_x), raw(metres(-150000)));
    longer = with_field(longer, ends_at + 16, 8, raw(road.end_x), raw(metres(150000)));
    must_be_refused("a road 300 km long", longer);
    must_be_refused("a road wider than any", with_field(good, ends_at + 32, 8, raw(road.width), raw(metres(1001))));
    must_be_refused("a road narrower than none", with_field(good, ends_at + 32, 8, raw(road.width), raw(metres(-1))));
    // The ground grid: width, height, then the cell.
    const std::size_t cell_at = offset_of(good, written(source.pathfinding())) + 8;
    const std::uint64_t cell = raw(source.pathfinding().cell_extent());
    must_be_refused("cells of a sixty-thousandth of a metre", with_field(good, cell_at, 8, cell, 1));
    must_be_refused("cells under a metre", with_field(good, cell_at, 8, cell, raw(Fixed::one()) - 1));
}

TEST(a_save_with_a_delivery_of_an_impossible_number_is_refused) {
    Simulation source;
    busy_match(source, 30);
    const Bytes good = save_to_bytes(source);
    check(!source.inbound_forces().empty(), "something is on its way");
    const Simulation::InboundForce& force = source.inbound_forces().front();
    mow::sim::ByteWriter start;
    start.u8(static_cast<std::uint8_t>(force.faction));
    start.u8(static_cast<std::uint8_t>(force.type));
    start.u32(force.arrive_tick);
    start.boolean(force.airdrop);
    start.i64(force.drop_x.raw());
    start.i64(force.drop_y.raw());
    start.u32(force.drop_sequence);
    const std::size_t count_at = offset_of(good, start.data()) + start.size();
    const auto count = static_cast<std::uint64_t>(static_cast<std::uint32_t>(force.count));
    const auto dropped = static_cast<std::uint64_t>(static_cast<std::uint32_t>(force.dropped));
    // The units still to land are counted and put down one at a time: two thousand million of them
    // never finish, and the count of a side's units overflows.
    must_be_refused("a stick of two thousand million", with_field(good, count_at, 4, count, 0x7FFFFFFF));
    must_be_refused("a stick of none", with_field(good, count_at, 4, count, 0));
    must_be_refused("more landed than the stick held", with_field(good, count_at + 4, 4, dropped, count + 1));
    must_be_refused("fewer than none landed", with_field(good, count_at + 4, 4, dropped, 0x80000000u));
}

// ---------------------------------------------------------------------------- replay files

namespace {

Bytes seal_replay(Bytes bytes) {
    if (bytes.size() < 16) return bytes;
    const std::uint64_t checksum = fnv(std::span<const std::uint8_t>(bytes.data(), bytes.size() - 8));
    put_le(bytes, bytes.size() - 8, checksum, 8);
    return bytes;
}

Replay recorded_match() {
    content::install_file_host_io();
    Simulation s;
    const ReplaySetup setup = broken_strait(5);
    const std::string problem = content::start_world(s, setup);
    if (!problem.empty()) throw std::runtime_error(problem);
    content::ReplayRecording recording(setup);
    const WorldSummary& world = s.world_summary();
    const auto player = static_cast<FactionId>(world.faction[0]);
    for (int tick = 0; tick < 230; ++tick) {
        if (tick % 20 == 0) {
            s.issue_move_commands({world.engineer[0]}, player, fx(-12300.0f - static_cast<float>(tick)), fx(400.0f), fx(10.0f));
            s.issue_queue_unit_command(player, UnitType::ELITE_MAIN_BATTLE_TANK, fx(-12000.0f), fx(500.0f));
        }
        s.step();
        recording.tick_done(s);
    }
    return recording.finish(s);
}

// What a host does with a replay it has read: plays it. Only the first ticks of it, because a replay
// may honestly claim to be long.
void play_a_little(Replay replay) {
    replay.end_tick = std::min<std::uint32_t>(replay.end_tick, 12);
    while (!replay.checkpoints.empty() && replay.checkpoints.back().tick >= replay.end_tick) replay.checkpoints.pop_back();
    Simulation simulation;
    const content::ReplayVerdict verdict = content::play_replay(replay, simulation);
    check(!verdict.message.empty(), "a verdict says something");
}

}  // namespace

TEST(damaged_replay_files_are_refused_or_read_whole) {
    const Replay recorded = recorded_match();
    const Bytes good = replay_to_bytes(recorded);
    check(seal_replay(good) == good && recorded.commands.size() > 10, "a replay with orders in it");
    Pcg32 random = generator(0x4E91, 5);
    Tally tally;
    std::vector<Replay> to_play;

    const auto try_replay = [&](const std::string& name, const Bytes& bytes) {
        input(name, [&] {
            Replay out;
            out.setup.scenario_id = "untouched";
            const std::string problem = replay_from_bytes(bytes, out);
            if (!problem.empty()) {
                ++tally.refused;
                check(out.setup.scenario_id == "untouched" && out.commands.empty(), "a refused replay wrote into its result");
                return;
            }
            ++tally.accepted;
            // (A yes-or-no byte may be any non-zero number, and is written back as 1.)
            const Bytes again = replay_to_bytes(out);
            Replay reread;
            check(again.size() == bytes.size() && replay_from_bytes(again, reread).empty() && replay_to_bytes(reread) == again,
                  "what was accepted writes back as a replay of the same size that reads the same");
            if (random.bounded(100) < 3 && to_play.size() < 70) to_play.push_back(out);
        });
    };

    for (std::size_t length = 0; length < good.size(); ++length) {
        const Bytes cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(length));
        try_replay("replay cut to " + std::to_string(length), cut);
        try_replay("sealed replay cut to " + std::to_string(length), seal_replay(cut));
    }
    check(tally.accepted == 0, "a replay cut short was accepted");
    for (std::size_t at = 0; at < good.size(); ++at) {
        for (const int width : {1, 4, 8}) {
            Bytes bytes = good;
            const std::uint64_t value = kHostile[random.bounded(static_cast<std::uint32_t>(std::size(kHostile)))];
            put_le(bytes, at, value, width);
            try_replay("replay " + std::to_string(width) + " bytes at " + std::to_string(at) + " := " + std::to_string(value),
                       seal_replay(bytes));
        }
        // Every four-byte count or length set far past the end.
        Bytes bytes = good;
        put_le(bytes, at, 0xFFFFFFF0u, 4);
        try_replay("replay large count at " + std::to_string(at), seal_replay(bytes));
    }
    for (int trial = 0; trial < 6000; ++trial) {
        Bytes bytes = good;
        for (std::uint32_t i = 0, n = 1 + random.bounded(4); i < n; ++i) {
            bytes[random.bounded(static_cast<std::uint32_t>(bytes.size()))] ^= static_cast<std::uint8_t>(1u << random.bounded(8));
        }
        try_replay("replay flip trial " + std::to_string(trial), trial % 5 == 0 ? bytes : seal_replay(bytes));
    }
    report("replay bytes", tally);
    check(tally.accepted > 0 && !to_play.empty(), "some damage lands where any value may stand");

    Tally played;
    for (std::size_t i = 0; i < to_play.size(); ++i) {
        input("playing accepted replay " + std::to_string(i), [&] { play_a_little(to_play[i]); });
        ++played.accepted;
    }
    report("accepted replays played", played);
}

// A replay's header decides what world is built and how long the player runs. Its checksum is no
// protection against a file made to harm: each of these has a good one.
TEST(a_replay_with_a_setup_or_a_length_no_match_could_have_is_refused) {
    const Replay recorded = recorded_match();
    Replay out;
    for (const std::uint32_t km : {0u, kMaxReplayMapKm + 1, 100000u, 10000000u, 0xFFFFFFFFu}) {
        Replay bad = recorded;
        bad.setup.map_size_km = km;
        input("replay of a " + std::to_string(km) + " km map", [&] {
            check(!replay_from_bytes(replay_to_bytes(bad), out).empty(), "a map of a size no match has is refused");
            Simulation simulation;
            const content::ReplayVerdict verdict = content::play_replay(bad, simulation);
            check(!verdict.matched && !verdict.message.empty(), "and playing it anyway only says why not");
        });
    }
    for (const char* name : {"", "..", "../broken_strait", "broken_strait/../broken_strait", "..\\..\\data", "/etc/passwd",
                             "C:\\Windows\\win.ini", "broken strait", "no_such_scenario"}) {
        Replay bad = recorded;
        bad.setup.scenario_id = name;
        input(std::string("replay of scenario '") + name + "'", [&] {
            Simulation simulation;
            const content::ReplayVerdict verdict = content::play_replay(bad, simulation);
            check(!verdict.matched && !verdict.message.empty(), "a scenario that is no name of one is not played");
            if (std::string(name) != "no_such_scenario") {
                check(!replay_from_bytes(replay_to_bytes(bad), out).empty(), "and the file is refused: the name is no folder name");
            }
        });
    }
    for (const std::uint32_t end : {kMaxReplayTicks + 1, 0x7FFFFFFFu, 0xFFFFFFFFu}) {
        Replay bad = recorded;
        bad.end_tick = end;
        input("replay ending at tick " + std::to_string(end), [&] {
            check(!replay_from_bytes(replay_to_bytes(bad), out).empty(), "a replay longer than any match is refused, not played for days");
        });
    }
    // The largest that is taken.
    Replay longest = recorded;
    longest.setup.map_size_km = kMaxReplayMapKm;
    longest.end_tick = kMaxReplayTicks;
    check(replay_from_bytes(replay_to_bytes(longest), out).empty(), "the limits themselves are accepted");
}

// ---------------------------------------------------------------------------- commands

namespace {

InputCommand hostile_command(Simulation& s, Pcg32& random, const std::vector<EntityId>& entities) {
    InputCommand command{};
    command.tick_id = random.bounded(20) == 0 ? random.next() : s.simulation_tick() + 1;
    const EntityId someone = entities[random.bounded(static_cast<std::uint32_t>(entities.size()))];
    command.entity_id = random.bounded(12) == 0 ? random.next() : someone;
    FactionId faction = FactionId::ELITE_PRECISION;
    const bool known = s.get_unit_faction_id(command.entity_id, faction);
    command.player_id = !known || random.bounded(12) == 0 ? static_cast<std::uint8_t>(random.next()) : static_cast<std::uint8_t>(faction);
    command.cmd_type = static_cast<std::uint8_t>(random.bounded(25) == 0 ? random.next() : random.bounded(18));
    const auto near = [&](Fixed place) {
        const std::int64_t metres = place.round_int() + static_cast<std::int64_t>(random.bounded(4001)) - 2000;
        return static_cast<std::int16_t>(std::clamp<std::int64_t>(metres, -32768, 32767));
    };
    if (random.bounded(4) == 0) {
        command.target_x = static_cast<std::int16_t>(random.next());
        command.target_y = static_cast<std::int16_t>(random.next());
    } else if (random.bounded(3) != 0) {
        command.target_x = near(s.get_unit_x(someone));
        command.target_y = near(s.get_unit_y(someone));
    }
    constexpr std::uint32_t kFlags[] = {Simulation::MOVE_QUEUE_FLAG, Simulation::STRUCTURE_ORDER_FLAG, Simulation::PARADROP_ORDER_FLAG,
                                        Simulation::FUEL_SHIPMENT_ORDER_FLAG, Simulation::ROAD_DELIVERY_ORDER_FLAG,
                                        Simulation::RAIL_DELIVERY_ORDER_FLAG, Simulation::SEA_DELIVERY_ORDER_FLAG,
                                        Simulation::NAVAL_ORDER_FLAG, Simulation::ENGINEER_BUILD_QUEUE_FLAG};
    switch (random.bounded(8)) {
        case 0: command.extra = 0; break;
        case 1: command.extra = random.bounded(40); break;
        case 2: command.extra = random.bounded(300); break;
        case 3: command.extra = kFlags[random.bounded(9)] | random.bounded(40); break;
        case 4: command.extra = kFlags[random.bounded(9)] | kFlags[random.bounded(9)] | (random.bounded(300) << 8) | random.bounded(256); break;
        case 5: command.extra = entities[random.bounded(static_cast<std::uint32_t>(entities.size()))]; break;
        case 6: command.extra = Simulation::POWER_ORDER_FLAG | (random.bounded(7) << 16) | random.bounded(140); break;
        default: command.extra = random.next(); break;
    }
    return command;
}

struct Fed {
    std::uint64_t hash = 0;
    std::size_t applied = 0;
};

// Plays on while feeding the simulation commands as a peer's batch or a recording would: put in
// its queue without any check, after a trip through the wire form.
Fed feed_commands(int ticks, int each_tick) {
    Simulation s;
    busy_match(s, 120);
    Pcg32 random = generator(0xC0DE, 11);
    const std::size_t before = s.command_log().size();
    std::vector<EntityId> entities;
    for (int tick = 0; tick < ticks; ++tick) {
        if (tick % 10 == 0 || entities.empty()) entities = s.get_entity_list();
        check(!entities.empty(), "the match still has something in it");
        std::vector<InputCommand> batch;
        for (int i = 0; i < each_tick; ++i) {
            const InputCommand made = hostile_command(s, random, entities);
            std::uint8_t wire[INPUT_COMMAND_WIRE_SIZE];
            check(serialize_input_command(made, wire, sizeof(wire)) == sizeof(wire), "encodes");
            InputCommand decoded{};
            check(deserialize_input_command(wire, sizeof(wire), decoded) == sizeof(wire), "decodes");
            // A group move: the same order to several units at once.
            if (random.bounded(10) == 0) {
                for (int copy = 0; copy < 5; ++copy) {
                    InputCommand same = decoded;
                    same.entity_id = entities[random.bounded(static_cast<std::uint32_t>(entities.size()))];
                    batch.push_back(same);
                }
            }
            batch.push_back(decoded);
        }
        input("commands at tick " + std::to_string(s.simulation_tick() + 1), [&] {
            // Half through the checked door, one at a time, and the rest straight into the queue.
            const std::size_t half = batch.size() / 2;
            for (std::size_t i = 0; i < half; ++i) s.submit_commands({batch[i]});
            s.command_manager().inject_local_commands(std::vector<InputCommand>(batch.begin() + static_cast<std::ptrdiff_t>(half), batch.end()));
            s.step();
        });
        if (tick % 100 == 99) {
            input("save after hostile commands at tick " + std::to_string(s.simulation_tick()), [&] {
                Simulation loaded;
                const std::string problem = load_from_bytes(loaded, save_to_bytes(s));
                check(problem.empty(), "the state these orders led to cannot be loaded: " + problem);
            });
        }
    }
    return {s.full_state_hash(), s.command_log().size() - before};
}

}  // namespace

TEST(any_decoded_command_is_carried_out_or_rejected_alike_every_time) {
    const Fed first = feed_commands(600, 30);
    std::cout << "    hostile commands: " << first.applied << " of about " << 600 * 30 << " were applied\n";
    check(first.applied > 300, "enough of them got through validation to exercise what follows it");
    const Fed second = feed_commands(600, 30);
    check(first.hash == second.hash && first.applied == second.applied, "the same orders give the same match");
}

// ---------------------------------------------------------------------------- mow_net

namespace {

namespace net = mow::net;

std::vector<Bytes> wire_messages() {
    net::Hello hello;
    hello.player = 1;
    hello.player_mask = 3;
    hello.input_delay_ticks = 3;
    hello.hash_interval_ticks = 20;
    net::StateHash state_hash{40, 1, 0x1234567890ABCDEFull};
    std::vector<Bytes> messages{net::encode(hello), net::encode(state_hash)};
    for (const std::size_t count : {std::size_t{0}, std::size_t{1}, std::size_t{7}, net::kMaxCommandsPerBatch}) {
        net::CommandBatch batch;
        batch.tick = 4;
        batch.player = 1;
        for (std::size_t i = 0; i < count; ++i) {
            InputCommand command{};
            command.tick_id = 4;
            command.player_id = 1;
            command.entity_id = static_cast<EntityId>(i + 1);
            command.cmd_type = static_cast<std::uint8_t>(i % 17);
            batch.commands.push_back(command);
        }
        messages.push_back(net::encode(batch));
    }
    return messages;
}

Bytes encoded(const net::Message& message) {
    return std::visit([](const auto& value) { return net::encode(value); }, message);
}

}  // namespace

TEST(damaged_lockstep_messages_decode_exactly_or_not_at_all) {
    Tally tally;
    Pcg32 random = generator(0x3E7, 13);
    const auto try_message = [&](const std::string& name, const Bytes& bytes) {
        input(name, [&] {
            // An exact-size copy, so that a sanitizer sees a read past the end.
            const std::unique_ptr<std::uint8_t[]> exact(new std::uint8_t[bytes.size() ? bytes.size() : 1]);
            std::copy(bytes.begin(), bytes.end(), exact.get());
            net::Message message = net::StateHash{7, 2, 9};
            std::uint16_t version = 0;
            const net::DecodeError error = net::decode(std::span<const std::uint8_t>(exact.get(), bytes.size()), message, &version);
            if (error != net::DecodeError::None) {
                ++tally.refused;
                const auto* untouched = std::get_if<net::StateHash>(&message);
                check(untouched && untouched->tick == 7 && untouched->hash == 9, "a refused message wrote into its result");
                return;
            }
            ++tally.accepted;
            check(encoded(message) == bytes, "an accepted message means exactly those bytes");
        });
    };
    int number = 0;
    for (const Bytes& good : wire_messages()) {
        const std::string which = "message " + std::to_string(number++);
        for (std::size_t length = 0; length <= good.size() + 24; length += good.size() > 600 && length > 80 && length + 40 < good.size() ? 7 : 1) {
            Bytes cut = good;
            cut.resize(length, 0);
            try_message(which + " at length " + std::to_string(length), cut);
        }
        for (std::size_t at = 0; at < std::min<std::size_t>(good.size(), 400); ++at) {
            for (const int width : {1, 2, 4, 8}) {
                for (const std::uint64_t value : {std::uint64_t{0xFFFFFFFFFFFFFFFFull}, std::uint64_t{0x7FFFFFFFull}, std::uint64_t{0x0101ull}, std::uint64_t{0}}) {
                    Bytes bytes = good;
                    put_le(bytes, at, value, width);
                    try_message(which + " " + std::to_string(width) + " bytes at " + std::to_string(at), bytes);
                }
            }
            for (int bit = 0; bit < 8; ++bit) {
                Bytes bytes = good;
                bytes[at] ^= static_cast<std::uint8_t>(1u << bit);
                try_message(which + " bit " + std::to_string(bit) + " at " + std::to_string(at), bytes);
            }
        }
    }
    try_message("a megabyte", Bytes(1u << 20, 0xFF));
    report("wire messages", tally);
}

TEST(a_lockstep_session_survives_whatever_its_peer_sends) {
    content::install_file_host_io();
    Pcg32 random = generator(0x10C, 17);
    int stopped = 0, running = 0;
    for (int trial = 0; trial < 120; ++trial) {
        Simulation host_world, peer_world;
        for (Simulation* world : {&host_world, &peer_world}) {
            world->start();
            world->enable_ai(false);
            world->create_unit_with_type(Fixed::from_int(5), Fixed::from_int(5), UnitType::ELITE_MAIN_BATTLE_TANK, FactionId::ELITE_PRECISION);
            world->create_unit_with_type(Fixed::from_int(40), Fixed::from_int(5), UnitType::MASS_SWARM_TANK, FactionId::MASS_WARFARE);
        }
        net::LoopbackLink link;
        net::LockstepConfig config;
        config.hash_interval_ticks = 5;
        net::LockstepSession host(host_world, config);
        config.local_player = 1;
        net::LockstepSession peer(peer_world, config);
        check(host.add_peer(1, link.end(0)) && peer.add_peer(0, link.end(1)), "the peers are added");
        check(host.start() && peer.start(), "the sessions start");
        for (int tick = 0, honest = static_cast<int>(random.bounded(12)); tick < honest; ++tick) {
            peer.advance();
            host.advance();
        }
        input("lockstep trial " + std::to_string(trial), [&] {
            const std::vector<Bytes> kinds = wire_messages();
            for (int message = 0; message < 40; ++message) {
                Bytes bytes = kinds[random.bounded(static_cast<std::uint32_t>(kinds.size()))];
                if (random.bounded(5) == 0) {
                    bytes.resize(random.bounded(300));
                    for (auto& byte : bytes) byte = static_cast<std::uint8_t>(random.next());
                } else if (random.bounded(3) != 0) {
                    // Aim at the tick, which says where in the session's memory it would be kept.
                    if (bytes.size() >= net::kHeaderBytes + 4) {
                        const std::uint64_t tick = random.bounded(4) == 0 ? random.next() : host.next_tick() + random.bounded(8);
                        put_le(bytes, net::kHeaderBytes, tick, 4);
                    }
                } else {
                    put_le(bytes, random.bounded(static_cast<std::uint32_t>(bytes.size())), random.next(), 1 << random.bounded(3));
                }
                link.end(1).send(bytes);
                if (random.bounded(2) == 0) host.advance();
                else host.poll();
            }
            for (int tick = 0; tick < 10; ++tick) host.advance();
        });
        (host.state() == net::SessionState::Running || host.state() == net::SessionState::Handshaking ? running : stopped) += 1;
    }
    std::cout << "    lockstep sessions fed hostile messages: " << stopped << " stopped with a reason, " << running << " still running\n";
}

// ---------------------------------------------------------------------------- the older readers

// The older TCP path (NetworkManager) and LAN discovery still run in the game, so what they read
// comes from the network too.
TEST(a_command_frame_claiming_more_commands_than_it_can_hold_is_refused) {
    struct Guarded {
        FrameCommandBatch batch;
        std::uint8_t guard[80000];
    };
    const auto room = std::make_unique<Guarded>();
    for (const std::uint32_t count : {MAX_COMMANDS_PER_TICK + 1, 1000u, 3270u, 65535u}) {
        std::memset(room->guard, 0xA5, sizeof(room->guard));
        // As large as a transport packet gets: every claimed command's bytes are there.
        Bytes packet(MAX_TRANSPORT_PACKET_SIZE, 0x11);
        put_le(packet, 4, count, 2);
        input("command frame claiming " + std::to_string(count), [&] {
            const std::size_t consumed = deserialize_frame_command_batch(packet.data(), packet.size(), room->batch);
            for (const std::uint8_t byte : room->guard) check(byte == 0xA5, "reading the frame wrote past the batch");
            check(consumed == 0, "a frame claiming more commands than a batch holds is refused");
        });
    }
    // The most a batch holds is read.
    Bytes full(sizeof(FrameCommandBatch), 0);
    put_le(full, 4, MAX_COMMANDS_PER_TICK, 2);
    check(deserialize_frame_command_batch(full.data(), full.size(), room->batch) == sizeof(FrameCommandBatch) &&
              room->batch.command_count == MAX_COMMANDS_PER_TICK,
          "a full frame is read");
}

TEST(a_discovery_packet_with_a_name_that_never_ends_is_read_no_further_than_the_name) {
    DiscoveryPacket packet{};
    packet.discovery_type = DiscoveryType::BROADCAST;
    std::memset(packet.server_name, 'A', sizeof(packet.server_name));
    std::memset(packet.map_hash, 'B', sizeof(packet.map_hash));
    Bytes bytes(sizeof(DiscoveryPacket), 0);
    check(serialize_discovery_packet(packet, bytes.data(), bytes.size()) == bytes.size(), "encodes");
    input("unterminated server name", [&] {
        DiscoveryClient client;
        ServerInfo info;
        check(client.handle_packet(bytes.data(), bytes.size(), info), "it is a broadcast");
        check(info.server_name == std::string(MAX_SERVER_NAME_LENGTH, 'A'),
              "the name is the 64 bytes of its field and nothing after them (got " + std::to_string(info.server_name.size()) + " bytes)");
    });
}

// The reply to a join request carries the server's map hash. It copied 64 bytes from wherever the
// hash stood, however short it was: from nothing at all on a server that was given none.
TEST(a_join_request_to_a_server_with_no_map_hash_is_answered_without_reading_past_it) {
    DiscoveryPacket join{};
    join.header.type = MessageType::SYNC_REQUEST;
    join.discovery_type = DiscoveryType::JOIN_REQUEST;
    Bytes bytes(sizeof(DiscoveryPacket), 0);
    check(serialize_discovery_packet(join, bytes.data(), bytes.size()) == bytes.size(), "encodes");
    for (const std::size_t length : {std::size_t{0}, std::size_t{3}}) {
        input("join request to a server with a map hash of " + std::to_string(length) + " bytes", [&] {
            DiscoveryServer server;
            ServerInfo info;
            info.map_hash.assign(length, 0x5C);
            server.set_server_info(info);
            check(server.handle_packet(bytes.data(), bytes.size()), "it is a join request");
        });
    }
}

TEST(damaged_packets_for_the_older_network_readers_are_taken_or_refused_cleanly) {
    Pcg32 random = generator(0x01D, 19);
    const auto batch = std::make_unique<FrameCommandBatch>();
    const auto snapshot = std::make_unique<Snapshot>();
    const auto delta = std::make_unique<DeltaSnapshot>();
    const std::size_t sizes[] = {0, 1, 7, 8, 15, 16, 19, 20, 23, 24, 31, 32, 100, 103, 104, 159, 160, 168, 169, 171, 172, 219, 220,
                                 5127, 5128, 5129, MAX_TRANSPORT_PACKET_SIZE};
    for (int trial = 0; trial < 6000; ++trial) {
        const std::size_t size = trial % 3 == 0 ? random.bounded(700) : sizes[random.bounded(static_cast<std::uint32_t>(std::size(sizes)))];
        // An exact-size block, so that a sanitizer sees a read past the end.
        const std::unique_ptr<std::uint8_t[]> block(new std::uint8_t[size ? size : 1]);
        for (std::size_t i = 0; i < size; ++i) block[i] = static_cast<std::uint8_t>(random.next());
        // Plausible counts and none, so the loops run.
        if (size >= 8 && random.bounded(2) == 0) {
            const std::uint32_t count = random.bounded(2) == 0 ? random.bounded(300) : 0xFFFFFFFFu;
            for (const std::size_t at : {std::size_t{4}, std::size_t{12}}) {
                for (int i = 0; i < 4 && at + i < size; ++i) block[at + i] = static_cast<std::uint8_t>(count >> (8 * i));
            }
        }
        input("older reader trial " + std::to_string(trial) + " of " + std::to_string(size) + " bytes", [&] {
            const std::uint8_t* data = block.get();
            InputCommand command{};
            check(deserialize_input_command(data, size, command) == (size >= INPUT_COMMAND_WIRE_SIZE ? INPUT_COMMAND_WIRE_SIZE : 0), "a command");
            check(deserialize_frame_command_batch(data, size, *batch) == 0 || batch->command_count <= MAX_COMMANDS_PER_TICK, "a frame");
            check(deserialize_snapshot(data, size, *snapshot) <= size, "a snapshot");
            check(deserialize_delta_snapshot(data, size, *delta) <= size, "a delta snapshot");
            DiscoveryPacket discovery{};
            check(deserialize_discovery_packet(data, size, discovery) <= size, "a discovery packet");
            JoinRequest request{};
            check(deserialize_join_request(data, size, request) <= size, "a join request");
            JoinResponse response{};
            check(deserialize_join_response(data, size, response) <= size, "a join response");
            ConnectionHandshake handshake{};
            check(deserialize_connection_handshake(data, size, handshake) <= size, "a handshake");
            SnapshotChecksum checksum{};
            check(deserialize_snapshot_checksum(data, size, checksum) <= size, "a checksum");
            DiscoveryClient client;
            ServerInfo info;
            if (client.handle_packet(data, size, info)) check(info.server_name.size() <= MAX_SERVER_NAME_LENGTH, "a name");
            DiscoveryServer server;
            server.handle_packet(data, size);   // answers a join request, with no socket open
            PortableSnapshot portable;
            decode_portable_snapshot(data, size, &portable);
        });
    }
}

TEST(damaged_portable_snapshots_are_taken_or_refused_cleanly) {
    const std::uint32_t ids[] = {1, 2, 3};
    const float values[] = {1.0f, 2.0f, 3.0f};
    const float health[] = {10.0f, 10.0f, 10.0f};
    const std::uint8_t dead[] = {0, 0, 0};
    Bytes good(4096, 0);
    std::size_t written_size = 0;
    check(encode_portable_snapshot(ids, values, values, values, values, values, values, health, health, dead, 3, 9, good.data(),
                                   good.size(), &written_size) == SnapshotError::OK,
          "encodes");
    good.resize(written_size);
    Pcg32 random = generator(0x5AB, 23);
    for (int trial = 0; trial < 20000; ++trial) {
        Bytes bytes = good;
        if (trial < static_cast<int>(good.size())) {
            bytes.resize(static_cast<std::size_t>(trial));
        } else {
            const int widths[] = {1, 2, 4};
            put_le(bytes, random.bounded(static_cast<std::uint32_t>(bytes.size())),
                   kHostile[random.bounded(static_cast<std::uint32_t>(std::size(kHostile)))], widths[random.bounded(3)]);
        }
        const std::unique_ptr<std::uint8_t[]> exact(new std::uint8_t[bytes.size() ? bytes.size() : 1]);
        std::copy(bytes.begin(), bytes.end(), exact.get());
        input("portable snapshot trial " + std::to_string(trial), [&] {
            PortableSnapshot out;
            const SnapshotError error = decode_portable_snapshot(exact.get(), bytes.size(), &out);
            if (error == SnapshotError::OK) check(out.entities.size() == out.entity_count && out.entity_count <= PORTABLE_SNAPSHOT_MAX_ENTITIES, "whole");
        });
    }
}

// The older replay container (src/replay/replay_writer.*). A file that stops short used to throw
// out of the reader, and again out of its destructor, which ends the program.
TEST(a_short_or_damaged_old_style_replay_is_refused_without_an_exception) {
    // (A name of its own: two runs at once, say a plain and a sanitizer build, must not share it.)
    const std::string path = temp_file("mow_mutation_old_replay_" +
                                       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".rpl");
    {
        ReplayWriter writer;
        check(writer.open(path), "written");
        ReplayMetadata metadata;
        metadata.map_name = "broken_strait";
        metadata.timestamp = 1;
        metadata.player_ids = {0, 1};
        writer.write_header(metadata);
        const Bytes snapshot(64, 7), command(INPUT_COMMAND_WIRE_SIZE, 3);
        writer.write_snapshot(snapshot.data(), snapshot.size());
        writer.write_command(command.data(), command.size());
        writer.close();
    }
    Bytes good;
    {
        std::ifstream file(path, std::ios::binary);
        good.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }
    check(good.size() > 40, "the file has something in it");
    const auto read_all = [&](const std::string& name, const Bytes& bytes) {
        {
            std::ofstream file(path, std::ios::binary | std::ios::trunc);
            file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }
        input(name, [&] {
            ReplayReader reader;
            if (!reader.open(path)) return;
            ReplayMetadata metadata;
            std::uint32_t crc = 0;
            if (!reader.read_header(metadata, crc)) return;
            Bytes data;
            if (!reader.read_snapshot(data)) return;
            for (int i = 0; i < 100 && reader.read_command(data); ++i) {}
        });
    };
    for (std::size_t length = 0; length <= good.size(); ++length) {
        read_all("old replay cut to " + std::to_string(length), Bytes(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(length)));
    }
    Pcg32 random = generator(0x0BB, 29);
    for (int trial = 0; trial < 600; ++trial) {
        Bytes bytes = good;
        put_le(bytes, random.bounded(static_cast<std::uint32_t>(bytes.size())),
               kHostile[random.bounded(static_cast<std::uint32_t>(std::size(kHostile)))], 4);
        if (trial % 3 == 0) bytes.resize(random.bounded(static_cast<std::uint32_t>(bytes.size()) + 1));
        read_all("old replay trial " + std::to_string(trial), bytes);
    }
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
}

int main(int argc, char** argv) {
    std::string only;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--only" && i + 1 < argc) only = argv[++i];
        else if (std::string(argv[i]) == "--trace") trace = true;
        if (std::string(argv[i]) == "--explore" && i + 1 < argc) explore = std::strtoull(argv[++i], nullptr, 10);
    }
    content::install_file_host_io();
    // An input that never returns is a failure with a name, not a silent time-out.
    std::thread([] {
        std::uint64_t seen = 0;
        int still = 0;
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
            const std::uint64_t now = heartbeat.load();
            still = now == seen ? still + 1 : 0;
            seen = now;
            if (still >= 180) {
                std::fprintf(stderr, "HANG: one input has run for three minutes: %s\n", current_input.c_str());
                std::fflush(stderr);
                std::_Exit(3);
            }
        }
    }).detach();
    std::cout << (MOW_WATCH_ALLOCATIONS ? "allocations are watched\n" : "a sanitizer build: allocations are not watched here\n");
    try {
        rts::test::test_runner().run_all(only);
    } catch (const std::exception&) {
        return 1;
    }
    return 0;
}
