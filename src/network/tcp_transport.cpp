#include "network/tcp_transport.hpp"
#include "network/socket_compat.hpp"
#include <cstring>
#include <cerrno>
#include <algorithm>

namespace rts {

TcpTransport::TcpTransport() = default;

TcpTransport::~TcpTransport() {
    disconnect();
}

bool TcpTransport::connect(const std::string& host, uint16_t port) {
    if (connected_) {
        disconnect();
    }

    socket_ = net::open_socket(AF_INET, SOCK_STREAM);
    if (socket_ < 0) {
        return false;
    }

    hostent* server = gethostbyname(host.c_str());
    if (!server) {
        net::close_socket(socket_);
        socket_ = -1;
        return false;
    }

    sockaddr_in server_addr{};
    std::memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = *reinterpret_cast<uint32_t*>(server->h_addr_list[0]);
    server_addr.sin_port = htons(port);

    if (::connect(socket_, reinterpret_cast<sockaddr*>(&server_addr), sizeof(server_addr)) < 0) {
        net::close_socket(socket_);
        socket_ = -1;
        return false;
    }

    connected_ = true;
    is_server_ = false;
    // Client and server use the same active socket abstraction below.
    client_socket_ = socket_;
    bytes_sent_ = 0;
    bytes_received_ = 0;

    return true;
}

bool TcpTransport::begin_connect(const std::string& host, uint16_t port) {
    disconnect();
    // The socket first: opening one is what starts Winsock, which looking a name up needs.
    socket_ = net::open_socket(AF_INET, SOCK_STREAM);
    if (socket_ < 0) return false;
    connecting_ = true;   // from here disconnect() closes it
    const hostent* server = gethostbyname(host.c_str());
    if (!server) {
        disconnect();
        return false;
    }
    sockaddr_in server_addr{};
    server_addr.sin_family = AF_INET;
    std::memcpy(&server_addr.sin_addr.s_addr, server->h_addr_list[0], sizeof(server_addr.sin_addr.s_addr));
    server_addr.sin_port = htons(port);
    net::set_blocking(socket_, false);
    if (::connect(socket_, reinterpret_cast<sockaddr*>(&server_addr), sizeof(server_addr)) < 0 && !net::connect_pending()) {
        disconnect();
        return false;
    }
    return true;
}

TcpTransport::Progress TcpTransport::poll_connect() {
    if (connected_) return Progress::Done;
    if (!connecting_ || socket_ < 0) return Progress::Failed;
    timeval none{};
    fd_set writable, failed;
    FD_ZERO(&writable);
    FD_ZERO(&failed);
    FD_SET(socket_, &writable);
    FD_SET(socket_, &failed);   // Winsock reports a refused connection here
    const int ready = select(socket_ + 1, nullptr, &writable, &failed, &none);
    if (ready == 0) return Progress::Pending;
    if (ready < 0 || net::socket_error(socket_) != 0 || !FD_ISSET(socket_, &writable)) {
        disconnect();
        return Progress::Failed;
    }
    net::set_blocking(socket_, true);
    connecting_ = false;
    connected_ = true;
    is_server_ = false;
    client_socket_ = socket_;
    bytes_sent_ = 0;
    bytes_received_ = 0;
    return Progress::Done;
}

TcpTransport::Progress TcpTransport::try_accept() {
    if (connected_) return Progress::Done;
    if (!is_server_ || socket_ < 0) return Progress::Failed;
    timeval none{};
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(socket_, &readable);
    const int ready = select(socket_ + 1, &readable, nullptr, nullptr, &none);
    if (ready == 0) return Progress::Pending;
    return ready > 0 && accept() ? Progress::Done : Progress::Failed;
}

bool TcpTransport::listen(uint16_t port, const std::string& address) {
    if (connected_) {
        disconnect();
    }

    socket_ = net::open_socket(AF_INET, SOCK_STREAM);
    if (socket_ < 0) {
        return false;
    }

    net::enable_option(socket_, SO_REUSEADDR);

    sockaddr_in server_addr{};
    std::memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = INADDR_ANY;
    server_addr.sin_port = htons(port);
    if (!address.empty() && inet_pton(AF_INET, address.c_str(), &server_addr.sin_addr) != 1) {
        net::close_socket(socket_);
        socket_ = -1;
        return false;
    }
    
    if (::bind(socket_, reinterpret_cast<sockaddr*>(&server_addr), sizeof(server_addr)) < 0) {
        net::close_socket(socket_);
        socket_ = -1;
        return false;
    }

    if (::listen(socket_, 1) < 0) {
        net::close_socket(socket_);
        socket_ = -1;
        return false;
    }

    is_server_ = true;
    client_socket_ = -1;

    return true;
}

bool TcpTransport::accept() {
    if (!is_server_ || socket_ < 0) {
        return false;
    }

    sockaddr_in client_addr{};
    socklen_t client_len = sizeof(client_addr);

    client_socket_ = ::accept(socket_, reinterpret_cast<sockaddr*>(&client_addr), &client_len);
    if (client_socket_ < 0) {
        return false;
    }

    connected_ = true;
    bytes_sent_ = 0;
    bytes_received_ = 0;

    return true;
}

void TcpTransport::disconnect() {
    if (client_socket_ >= 0) {
        net::close_socket(client_socket_);
        client_socket_ = -1;
    }

    // A listening socket, or a connection still being made. (A made connection's socket is
    // client_socket_, closed above.)
    if (socket_ >= 0 && (is_server_ || connecting_)) {
        net::close_socket(socket_);
        socket_ = -1;
    }

    connecting_ = false;
    connected_ = false;
    is_server_ = false;
    socket_ = -1;
}

size_t TcpTransport::available() const {
    if (client_socket_ < 0) {
        return 0;
    }

    return net::bytes_available(client_socket_);
}

size_t TcpTransport::read(uint8_t* buffer, size_t size) {
    if (client_socket_ < 0) {
        return 0;
    }

    ssize_t n = net::recv_available(client_socket_, buffer, size);
    if (n <= 0) {
        return 0;
    }

    bytes_received_ += static_cast<size_t>(n);
    return static_cast<size_t>(n);
}

size_t TcpTransport::write(const uint8_t* data, size_t size) {
    if (client_socket_ < 0) {
        return 0;
    }

    ssize_t n = net::send_bytes(client_socket_, data, size);
    if (n <= 0) {
        return 0;
    }

    bytes_sent_ += static_cast<size_t>(n);
    return static_cast<size_t>(n);
}

bool TcpTransport::poll(float timeout_ms) {
    if (client_socket_ < 0) {
        return false;
    }

    timeval tv;
    tv.tv_sec = static_cast<long>(timeout_ms / 1000.0f);
    tv.tv_usec = static_cast<long>((timeout_ms - tv.tv_sec * 1000.0f) * 1000.0f);

    fd_set read_fds;
    FD_ZERO(&read_fds);
    FD_SET(client_socket_, &read_fds);

    int ret = select(client_socket_ + 1, &read_fds, nullptr, nullptr, &tv);
    return ret > 0;
}

} // namespace rts
