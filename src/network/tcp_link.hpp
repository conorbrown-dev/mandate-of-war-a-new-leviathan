#pragma once

// mow_net's Transport over the existing TcpTransport. TCP is a stream of bytes, so
// each message travels as a four-byte little-endian length and then its bytes.
//
// Set the connection up on socket() (listen() and accept(), or connect(); those calls
// block), then hand this link to a LockstepSession. receive() never waits. send()
// can, if the peer has stopped reading and the socket's buffer is full, which lockstep
// traffic is too small and too bounded to cause.
//
// It uses only the stream half of TcpTransport; do not also call its typed
// send_* and recv_* methods, which frame things differently, on the same socket.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "mow/net/transport.hpp"
#include "network/tcp_transport.hpp"

namespace rts {

class TcpLink final : public mow::net::Transport {
public:
    TcpLink() = default;

    TcpTransport& socket() { return socket_; }

    // The way to set a link up without waiting, then hand it over: progress() takes the caller
    // that joins, or retries the connection until the other end listens. False if the port
    // cannot be listened on, or the address is no address.
    bool listen_on(const std::string& address, std::uint16_t port);
    bool connect_to(const std::string& host, std::uint16_t port);
    void progress() override;
    std::string problem() const override { return problem_; }

    mow::net::LinkState state() const override;
    bool send(std::span<const std::uint8_t> message) override;
    bool receive(std::vector<std::uint8_t>& message) override;
    // Final: a closed link does not reopen.
    void close() override;

private:
    // Moves what the socket already holds into incoming_, and notices a peer that left.
    void pump();
    bool take_frame(std::vector<std::uint8_t>& message);
    void prepare_socket();

    TcpTransport socket_;
    enum class Setup { ByCaller, Listening, Connecting };
    Setup setup_ = Setup::ByCaller;
    std::string host_;
    std::uint16_t port_ = 0;
    std::string problem_;
    std::vector<std::uint8_t> incoming_;  // bytes not yet handed out
    bool prepared_ = false;
    bool closed_ = false;
};

}  // namespace rts
