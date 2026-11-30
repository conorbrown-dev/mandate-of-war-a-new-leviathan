#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace rts {

// One TCP connection, either made or taken, as a stream of bytes. mow_net's messages go over
// it through TcpLink (tcp_link.hpp).
class TcpTransport {
public:
    TcpTransport();
    ~TcpTransport();

    bool connect(const std::string& host, uint16_t port);
    // `address` is the local IPv4 address to listen on, "127.0.0.1" for this machine alone;
    // empty listens on every interface.
    bool listen(uint16_t port, const std::string& address = {});
    bool accept();

    // The same two without waiting, for a caller that has a frame to draw. try_accept takes a
    // caller that is already waiting, if there is one. begin_connect starts; poll_connect says
    // how it stands, and after Failed begin_connect may be called again.
    enum class Progress { Pending, Done, Failed };
    Progress try_accept();
    bool begin_connect(const std::string& host, uint16_t port);
    Progress poll_connect();

    void disconnect();

    bool is_connected() const { return connected_; }
    bool is_server() const { return is_server_; }

    int client_socket() const { return client_socket_; }

    size_t available() const;
    size_t read(uint8_t* buffer, size_t size);
    size_t write(const uint8_t* data, size_t size);

    bool poll(float timeout_ms);

    uint64_t bytes_sent() const { return bytes_sent_; }
    uint64_t bytes_received() const { return bytes_received_; }

private:
    int socket_{-1};
    int client_socket_{-1};
    bool connecting_{false};
    bool connected_{false};
    bool is_server_{false};

    uint64_t bytes_sent_{0};
    uint64_t bytes_received_{0};
};

} // namespace rts
