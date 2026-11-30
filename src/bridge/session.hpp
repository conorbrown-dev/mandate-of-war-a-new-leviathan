#pragma once

// The bridge's whole job, as one small class with no engine in it.
//
//   submit_command   an order as a view gives one. Offline it becomes a command that the next
//                    tick applies. In a network match every order, this one and every other
//                    issuer's, goes to the lockstep session instead (bridge/net_match.hpp).
//   advance          real seconds in, whole ticks out (the frame clock), then one snapshot of the
//                    world for the presentation.
//   poses / changes  what to draw: blended poses for the units the presentation lists, and which
//                    units appeared or disappeared since it last asked.
//
// The GDExtension (gdextension/gd_extension.cpp) only converts Godot arrays to and from the
// arguments here. Everything that decides anything is in this class or below it, so the headless
// runner and the tests drive exactly the code the game does.

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "bridge/frame_clock.hpp"
#include "bridge/net_match.hpp"
#include "bridge/snapshot.hpp"
#include "simulation/simulation.hpp"

namespace rts::bridge {

struct FrameResult {
    int ticks = 0;          // ticks this advance ran
    uint32_t tick = 0;      // the simulation's tick now
    double fraction = 0.0;  // how far into the next tick the clock is
};

class Session {
public:
    explicit Session(Simulation& simulation);

    // Puts an order in the queue for the next tick. Returns how many of `entity_ids` it was
    // accepted for; 0 for a bad player, no units, an id that is not positive, or a position that
    // is not a number. The simulation judges the rest (a command type that does not exist,
    // ownership, resources, dead targets), the same way on every machine.
    size_t submit_command(uint8_t player_id, uint8_t command_type, std::span<const int32_t> entity_ids,
                          double x, double y, uint32_t extra);

    // Runs the ticks `real_seconds` bought and, if any ran, captures a snapshot of the result.
    FrameResult advance(double real_seconds);

    // Blended poses for `ids` at the clock's current fraction.
    void poses(std::span<const int32_t> ids, PresentedPoses& out);

    // A new match has started: normal speed, no half-run tick, no old snapshots or pending changes.
    // Lets go of any network match, and forgets what the last world was built from.
    void new_match();

    // The network match (see net_match.hpp for what changes while one is attached). Both
    // machines first build the same world and say here what it was built from, and the view's
    // visual pack; then one hosts and one joins. Each answers "" or why not.
    void set_match_content(const ScenarioDefinition& scenario) { match_content_ = scenario; }
    void set_visual_pack(const VisualPack& pack) { visual_pack_ = pack; }
    // `address` is the local address to listen on ("127.0.0.1": this machine alone; empty: all).
    std::string host_network(const std::string& address, std::uint16_t port, NetSettings settings);
    std::string join_network(const std::string& host, std::uint16_t port, NetSettings settings);
    // Over any link. `settings.identity` is filled in here from the content and the visual pack.
    std::string begin_network(std::unique_ptr<mow::net::Transport> link, NetSettings settings);
    // Leaves the network match, if there is one, and stops the world it was played in: a
    // match left is not one to play on alone. A host calls this before it replaces the world.
    void leave_network();
    bool networked() const { return net_.attached(); }
    NetStatus network_status() const { return net_.status(); }

    FrameClock& clock() { return clock_; }
    const FrameClock& clock() const { return clock_; }
    SnapshotHistory& snapshots() { return snapshots_; }
    Simulation& simulation() { return simulation_; }

private:
    Simulation& simulation_;
    NetMatch net_;   // before the clock, which may hold it as its gate
    std::optional<ScenarioDefinition> match_content_;
    VisualPack visual_pack_;
    FrameClock clock_;
    SnapshotHistory snapshots_;
};

}  // namespace rts::bridge
