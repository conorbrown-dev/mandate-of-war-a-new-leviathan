#pragma once

// A network match as the bridge runs it: a lockstep session (net/) between this machine's
// simulation and one peer's, over a Transport.
//
// While one is attached:
//   - every order the host gives goes to the session, through the simulation's order sink
//     (Simulation::set_order_sink). Nothing the host orders reaches the simulation's queue
//     except through the session, on both machines alike, input_delay ticks later;
//   - the frame clock asks it for each tick (TickGate): a tick runs only when both players'
//     orders for it are here, and the speed is locked at 1;
//   - the whole-state hashes are compared every hash_interval ticks; a difference stops the
//     match and is reported with its tick;
//   - a peer that never connects, never answers or goes quiet is given up after a time, with a
//     message saying which and at what tick. mow_net has no clock, so the timing is here,
//     in the real time the frames report.
// A match that has stopped for any reason stays stopped: no tick runs and no order is taken
// until it is left (a new match).
//
// Both machines must build the same world before attaching (the same scenario, map size, seed
// and data). The handshake compares the build, the map, the content hash, the visual pack, the
// settings and the starting state, and refuses a difference with a message that names it.
//
// Godot-free, as all of src/bridge is: tests and mow_netplay drive exactly this.

#include <array>
#include <cstdint>
#include <memory>
#include <string>

#include "bridge/build_identity.hpp"
#include "bridge/frame_clock.hpp"
#include "mow/net/lockstep.hpp"
#include "mow/net/transport.hpp"
#include "simulation/scenario_definition.hpp"
#include "simulation/simulation.hpp"

namespace rts::bridge {

// The number two builds must share to play together is kNetworkBuildVersion, which is not kept by
// hand: the build makes it from the rule sources (bridge/build_identity.hpp,
// sim/cmake/mow_build_identity.cmake). The save format version and the command layout's version
// travel beside it.

// The visual pack the view draws with. An empty id: none declared.
struct VisualPack {
    std::string id;
    std::uint32_t version = 0;
    std::string sha256;   // 64 hexadecimal digits
};

// Who this build is and what the match is played from: the build versions, the scenario's id,
// the content hash (content::match_content_hash) of the scenario as it was built, and the
// visual pack. Throws when the content cannot be had.
mow::net::MatchIdentity make_match_identity(const ScenarioDefinition& scenario, const VisualPack& pack);

struct NetSettings {
    std::uint8_t local_player = 0;
    std::uint8_t player_mask = 0b011;   // the host is player 0, the one who joins player 1
    std::uint32_t input_delay_ticks = 3;
    std::uint32_t hash_interval_ticks = 20;
    // Real seconds: how long to wait for the connection, and how long a connected peer may
    // leave the match waiting.
    double connect_timeout_seconds = 120.0;
    // A match that has begun is given up after this long with nothing from the other player.
    // A stalled connection (a Wi-Fi or VPN hiccup) often comes back within a minute, and a match
    // that is given up cannot be rejoined, so this is long; the view counts the wait down.
    double silence_timeout_seconds = 60.0;
    // How long a connected peer may take to say who it is. A match started from a lobby waits
    // here while the other computer builds its world, which can take longer than any silence in
    // play. 0: the silence limit.
    double handshake_timeout_seconds = 0.0;
    mow::net::MatchIdentity identity;
};

enum class NetPhase : std::uint8_t {
    Offline,       // no network match attached
    Connecting,    // the link is not up yet
    Handshaking,   // waiting for the peer to say who it is
    Running,
    // The rest are final.
    Refused,       // the peer's build, content, settings or world differ
    Desynced,      // the two states differ
    TimedOut,      // no connection, or a silent peer
    Disconnected,  // the link closed
    Failed         // the peer broke the protocol, or the match could not go on
};

const char* phase_name(NetPhase phase);

struct NetStatus {
    NetPhase phase = NetPhase::Offline;
    std::string message;                // why, in a final phase; what is awaited, otherwise
    std::uint8_t local_player = 0;
    std::uint32_t tick = 0;             // the last tick run
    std::uint32_t confirmed_tick = 0;   // the newest hash both agreed on
    std::uint32_t desync_tick = 0;      // 0 unless Desynced
    std::uint8_t waiting_for = 0;       // a bit for each player a tick is waiting on
    double silent_seconds = 0.0;        // how long a tick has been waiting, while one is
    double silence_limit_seconds = 0.0; // after which the match is given up
};

class NetMatch final : public TickGate {
public:
    explicit NetMatch(Simulation& simulation) : simulation_(simulation) {}
    NetMatch(const NetMatch&) = delete;
    NetMatch& operator=(const NetMatch&) = delete;
    ~NetMatch() override { leave(); }

    // Attaches a network match to a world that is built and has run no tick. The world is then
    // given the settings both peers need, which are part of its state: no AI for a side a
    // player plays (and so none of its scripted assault), and each of two players' own
    // intelligence records. Takes over the host's orders. Empty, or why not.
    std::string begin(std::unique_ptr<mow::net::Transport> link, const NetSettings& settings);
    // Lets go of the match: the link closes and orders go to the simulation again. The caller
    // stops or replaces the world; it is not one to play on alone.
    void leave();
    bool attached() const { return link_ != nullptr; }

    // The frame clock's: one tick, if the session allows it.
    bool run_tick() override;
    // Once a frame, after the clock: `real_seconds` passed and `ticks` ran. Moves a pending
    // connection along, reads what has arrived and gives up a peer that has been too long.
    void elapse(double real_seconds, int ticks);

    NetStatus status() const;

private:
    bool take_orders(const std::vector<InputCommand>& commands);
    // Starts the session once the link is up.
    void connect_session();
    // Moves the phase on from what the session says.
    void follow_session();
    void finish(NetPhase phase, std::string message);
    bool over() const { return phase_ > NetPhase::Running; }

    Simulation& simulation_;
    NetSettings settings_;
    // The session uses the link, so it is declared after it and destroyed first.
    std::unique_ptr<mow::net::Transport> link_;
    std::unique_ptr<mow::net::LockstepSession> session_;
    Simulation::OrderSink earlier_sink_;
    NetPhase phase_ = NetPhase::Offline;
    std::string message_;
    std::uint32_t desync_tick_ = 0;
    std::uint8_t waiting_for_ = 0;
    double connecting_seconds_ = 0.0;
    double silent_seconds_ = 0.0;
};

}  // namespace rts::bridge
