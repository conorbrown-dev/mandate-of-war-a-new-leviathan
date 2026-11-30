#include "network/tcp_link.hpp"

#include <algorithm>
#include <array>

#include "mow/net/wire.hpp"
#include "network/socket_compat.hpp"
#if !defined(_WIN32)
#include <netinet/tcp.h>
#endif

namespace rts {

namespace {

constexpr std::size_t kLengthBytes = 4;
// Enough for many ticks of traffic. Reading stops here until frames are taken, so a
// flooding peer fills its own socket buffer rather than our memory.
constexpr std::size_t kIncomingLimit = 16 * (kLengthBytes + mow::net::kMaxMessageBytes);

}  // namespace

mow::net::LinkState TcpLink::state() const {
    if (closed_) return mow::net::LinkState::Closed;
    return socket_.is_connected() ? mow::net::LinkState::Connected : mow::net::LinkState::Connecting;
}

bool TcpLink::listen_on(const std::string& address, std::uint16_t port) {
    if (!socket_.listen(port, address)) {
        problem_ = "cannot listen on " + (address.empty() ? std::string("port ") : address + ":") + std::to_string(port);
        return false;
    }
    setup_ = Setup::Listening;
    return true;
}

bool TcpLink::connect_to(const std::string& host, std::uint16_t port) {
    host_ = host;
    port_ = port;
    setup_ = Setup::Connecting;
    if (!socket_.begin_connect(host, port)) {
        problem_ = "cannot reach " + host + ":" + std::to_string(port);
        return false;
    }
    return true;
}

void TcpLink::progress() {
    if (state() != mow::net::LinkState::Connecting) return;
    if (setup_ == Setup::Listening) {
        if (socket_.try_accept() == TcpTransport::Progress::Done) problem_.clear();
    } else if (setup_ == Setup::Connecting) {
        const TcpTransport::Progress progress = socket_.poll_connect();
        if (progress == TcpTransport::Progress::Done) {
            problem_.clear();
        } else if (progress == TcpTransport::Progress::Failed) {
            // Nobody is listening yet, or nobody ever will: the caller decides when to give up.
            problem_ = "the connection to " + host_ + ":" + std::to_string(port_) + " was refused";
            socket_.begin_connect(host_, port_);
        }
    }
}

// Lockstep sends small messages that matter at once; without this, TCP may hold one
// back until the previous one is acknowledged.
void TcpLink::prepare_socket() {
    if (prepared_) return;
    prepared_ = true;
    const int enabled = 1;
    ::setsockopt(socket_.client_socket(), IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&enabled),
                 sizeof(enabled));
}

bool TcpLink::send(std::span<const std::uint8_t> message) {
    if (state() != mow::net::LinkState::Connected) return false;
    if (message.empty() || message.size() > mow::net::kMaxMessageBytes) return false;
    prepare_socket();
    std::vector<std::uint8_t> frame;
    frame.reserve(kLengthBytes + message.size());
    const auto length = static_cast<std::uint32_t>(message.size());
    for (std::size_t index = 0; index < kLengthBytes; ++index) {
        frame.push_back(static_cast<std::uint8_t>((length >> (8 * index)) & 0xFFu));
    }
    frame.insert(frame.end(), message.begin(), message.end());
    std::size_t sent = 0;
    while (sent < frame.size()) {
        const std::size_t count = socket_.write(frame.data() + sent, frame.size() - sent);
        if (count == 0) {
            // Part of a frame may have gone: the stream can no longer be trusted.
            close();
            return false;
        }
        sent += count;
    }
    return true;
}

void TcpLink::pump() {
    if (state() != mow::net::LinkState::Connected) return;
    prepare_socket();
    std::array<std::uint8_t, 4096> chunk{};
    while (incoming_.size() < kIncomingLimit && socket_.poll(0)) {
        // Readable with nothing to read means the peer has closed (or the socket failed).
        const std::size_t waiting = socket_.available();
        const std::size_t count = waiting == 0 ? 0 : socket_.read(chunk.data(), std::min(waiting, chunk.size()));
        if (count == 0) {
            close();
            return;
        }
        incoming_.insert(incoming_.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(count));
    }
}

bool TcpLink::take_frame(std::vector<std::uint8_t>& message) {
    if (incoming_.size() < kLengthBytes) return false;
    std::uint32_t length = 0;
    for (std::size_t index = 0; index < kLengthBytes; ++index) {
        length |= static_cast<std::uint32_t>(incoming_[index]) << (8 * index);
    }
    if (length == 0 || length > mow::net::kMaxMessageBytes) {
        // There is no finding the next frame after a bad length.
        incoming_.clear();
        close();
        return false;
    }
    if (incoming_.size() < kLengthBytes + length) return false;
    const auto first = incoming_.begin() + static_cast<std::ptrdiff_t>(kLengthBytes);
    const auto last = first + static_cast<std::ptrdiff_t>(length);
    message.assign(first, last);
    incoming_.erase(incoming_.begin(), last);
    return true;
}

bool TcpLink::receive(std::vector<std::uint8_t>& message) {
    // Frames already read are handed out even after the link has closed.
    if (take_frame(message)) return true;
    pump();
    return take_frame(message);
}

void TcpLink::close() {
    if (closed_) return;
    closed_ = true;
    socket_.disconnect();
}

}  // namespace rts
