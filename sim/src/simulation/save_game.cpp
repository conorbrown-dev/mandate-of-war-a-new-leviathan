#include "simulation/save_game.hpp"

#include "mow/sim/bytes.hpp"
#include "mow/sim/hash.hpp"
#include "simulation/simulation.hpp"

namespace rts {

namespace {

constexpr uint8_t kMagic[4] = {'M', 'O', 'W', 'S'};
constexpr size_t kHeaderBytes = 4 + 4 + 4 + 8 + 8;

uint64_t hash_of(std::span<const uint8_t> bytes) {
    mow::sim::Fnv1a64 hash;
    hash.bytes(bytes);
    return hash.digest();
}

}  // namespace

std::vector<uint8_t> save_to_bytes(const Simulation& simulation) {
    mow::sim::ByteWriter state;
    simulation.write_full_state(state);
    mow::sim::ByteWriter out;
    for (const uint8_t letter : kMagic) out.u8(letter);
    out.u32(kSaveFormatVersion);
    out.u32(simulation.simulation_tick());
    out.u64(state.size());
    out.u64(hash_of(state.data()));
    out.bytes(state.data());
    return out.data();
}

std::string load_from_bytes(Simulation& simulation, std::span<const uint8_t> bytes) {
    if (bytes.size() < kHeaderBytes) return "this is not a saved game (too short to have a header)";
    mow::sim::ByteReader header(bytes);
    for (const uint8_t letter : kMagic) {
        if (header.u8() != letter) return "this is not a saved game (wrong file signature)";
    }
    const uint32_t version = header.u32();
    if (version != kSaveFormatVersion) {
        return "this save is format version " + std::to_string(version) + " and this build reads version " +
               std::to_string(kSaveFormatVersion) + "; it cannot be loaded";
    }
    const uint32_t tick = header.u32();
    const uint64_t size = header.u64();
    const uint64_t hash = header.u64();
    if (size != bytes.size() - kHeaderBytes) {
        return "the save is damaged: it says its state is " + std::to_string(size) + " bytes but " +
               std::to_string(bytes.size() - kHeaderBytes) + " follow";
    }
    const std::span<const uint8_t> state = bytes.subspan(kHeaderBytes);
    if (hash_of(state) != hash) return "the save is damaged: its checksum does not match";
    // The state starts with its tick; the header repeats it for tools that only read the header.
    if (mow::sim::ByteReader(state).u32() != tick) return "the save is damaged: its header names another tick than its state";
    // What is read must hash to what was written, or the reader disagrees with its writer; that
    // is found in the trial read, so a refusal leaves the simulation as it was.
    if (!simulation.read_full_state(state, hash)) return "the save could not be read (" + simulation.load_error() + ")";
    return {};
}

}  // namespace rts
