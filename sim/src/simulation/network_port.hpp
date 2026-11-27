#pragma once

#include "simulation/coord.hpp"
#include "network/types.hpp"

namespace rts {

// The only thing the simulation knows about networking. A transport (today
// NetworkManager, in the network library) implements it and is attached with
// Simulation::set_network_port(). The simulation never owns, creates or links
// the transport, and with no port attached it behaves as a local match.
//
// The port moves commands in and out and is pumped once per tick. It does not
// read or write simulation state through this interface.
class NetworkPort {
public:
    virtual ~NetworkPort() = default;

    virtual bool is_connected() const = 0;
    // Stays true after a disconnect until reset(), so pacing stays locked.
    virtual bool is_multiplayer_session() const = 0;

    virtual void send_command(const InputCommand& command) = 0;
    virtual bool receive_command(InputCommand& command) = 0;

    // Start of every tick: pull what has arrived from the wire.
    virtual void receive_packets() = 0;
    // End of every tick: send, retransmit, compare checksums.
    virtual void update(Coord delta_ms) = 0;

    virtual void reset() = 0;
    // The simulation is going away; drop every pointer to it.
    virtual void simulation_destroyed() = 0;
};

}  // namespace rts
