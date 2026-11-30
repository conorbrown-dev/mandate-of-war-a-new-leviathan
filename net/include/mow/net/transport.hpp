#pragma once
// The one thing mow_net asks of whatever moves its bytes. Today that is the
// existing TCP stack (src/network/tcp_link.hpp) and, in tests, an in-memory
// loopback (loopback.hpp).
//
// The contract a transport must keep:
//   - send() takes one whole message, receive() hands back one whole message;
//   - every message sent arrives once and unchanged, or the link closes;
//   - arrival ORDER is not promised (lockstep.hpp does not rely on it);
//   - neither call waits for the peer.

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace mow::net {

enum class LinkState : std::uint8_t {
    Connecting,  // not usable yet
    Connected,
    Closed       // for good; messages that already arrived can still be received
};

class Transport {
public:
    virtual ~Transport() = default;

    virtual LinkState state() const = 0;
    // Moves a connection that is still being made along, without waiting for anything.
    // A link that is made when it is created has nothing to do here.
    virtual void progress() {}
    // Why a connection has not been made, if the link knows. For a message to the player.
    virtual std::string problem() const { return {}; }
    // False when the message was not taken (not connected, too long for the link, or the
    // link failed while sending).
    virtual bool send(std::span<const std::uint8_t> message) = 0;
    // The next message that has arrived, if any. False leaves `message` unspecified.
    virtual bool receive(std::vector<std::uint8_t>& message) = 0;
    virtual void close() = 0;
};

}  // namespace mow::net
