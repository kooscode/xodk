// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// TCP and UDP over IPv4, once the network has started (<xodk/network/network.hpp>). A socket is an object the caller owns:
// it closes when it is destroyed, and it moves but does not copy. Every call that can wait takes a timeout (WAIT_FOREVER by
// default), and WaitForSockets lets one thread serve many sockets. The C API is <xodk/network/sockets.h>.
//
//     network::TcpListener listener;
//     network::Listen(listener, 80);
//     network::TcpConnection client;
//     if (network::Accept(listener, client) == network::Result::SUCCESS)
//         network::Send(client, "HTTP/1.1 200 OK\r\n\r\nHello");

#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <xodk/network/network.hpp>
#include <span>
#include <string_view>

namespace xodk::network {

// --- Results

enum class Result : uint8_t {
    SUCCESS,
    TIMED_OUT,           // nothing happened within the timeout
    CLOSED,              // the other end closed the connection, or the socket is not open
    NOT_STARTED,         // the network has not been started (Initialize)
    ADDRESS_IN_USE,      // another socket has the port
    CONNECTION_REFUSED,  // nothing listens at the other end
    CONNECTION_RESET,    // the other end dropped the connection
    UNREACHABLE,         // no route to the other end
    UNKNOWN_HOST,        // the name has no address
    OUT_OF_RESOURCES,    // too many sockets, or no memory
    INVALID_ARGUMENT,
    FAILED,              // anything else
};

[[nodiscard]] const char *DescribeResult(Result result);

// Waits as long as it takes.
inline constexpr std::chrono::milliseconds WAIT_FOREVER{-1};

// An address and port.
struct Endpoint {
    Ipv4Address address;
    uint16_t port;
};

// --- Sockets

// What the three kinds of socket share: their handle, closed by the destructor. Moving one leaves the source closed.
class Socket {
public:
    Socket() = default;
    ~Socket();
    Socket(Socket &&other) noexcept;
    Socket &operator=(Socket &&other) noexcept;
    Socket(const Socket &) = delete;
    Socket &operator=(const Socket &) = delete;

    [[nodiscard]] bool IsOpen() const
    {
        return handle >= 0;
    }

private:
    friend struct SocketHandle;
    int handle = -1;
};

// A TCP socket that waits for connections (Listen, Accept).
class TcpListener : public Socket {};

// A TCP connection, accepted or made (Accept, Connect).
class TcpConnection : public Socket {};

// A UDP socket (Bind, SendTo, ReceiveFrom).
class UdpSocket : public Socket {};

// Closes the socket (as its destructor does); a closed socket can be opened again.
void Close(Socket &socket);

// --- TCP

// Opens listener for connections to port on every address; backlog connections may wait to be accepted.
[[nodiscard]] Result Listen(TcpListener &listener, uint16_t port, int backlog = 8);

// Takes the next connection waiting on listener into connection (closing what connection held), and its address into
// peer (or null).
[[nodiscard]] Result Accept(TcpListener &listener, TcpConnection &connection, Endpoint *peer = nullptr,
                            std::chrono::milliseconds timeout = WAIT_FOREVER);

// Connects to remote.
[[nodiscard]] Result Connect(TcpConnection &connection, Endpoint remote, std::chrono::milliseconds timeout = WAIT_FOREVER);

// Sends all of data; sent (or null) gets how much went before a failure.
[[nodiscard]] Result Send(TcpConnection &connection, std::span<const std::byte> data, size_t *sent = nullptr,
                          std::chrono::milliseconds timeout = WAIT_FOREVER);

[[nodiscard]] inline Result Send(TcpConnection &connection, std::string_view text, size_t *sent = nullptr,
                                 std::chrono::milliseconds timeout = WAIT_FOREVER)
{
    return Send(connection, std::as_bytes(std::span(text)), sent, timeout);
}

// Receives what has arrived, up to buffer's size, waiting for at least one byte. CLOSED when the other end has closed
// the connection and everything it sent has been received.
[[nodiscard]] Result Receive(TcpConnection &connection, std::span<std::byte> buffer, size_t *received,
                             std::chrono::milliseconds timeout = WAIT_FOREVER);

// The other end's address.
[[nodiscard]] Result GetPeer(const TcpConnection &connection, Endpoint *peer);

// --- UDP

// Opens socket on port (0: any free port) on every address.
[[nodiscard]] Result Bind(UdpSocket &socket, uint16_t port);

// Sends one datagram to remote; Ipv4Address {255, 255, 255, 255} broadcasts it.
[[nodiscard]] Result SendTo(UdpSocket &socket, Endpoint remote, std::span<const std::byte> data);

// Receives one datagram, up to buffer's size (the rest of a longer one is dropped), and where it came from (or null).
[[nodiscard]] Result ReceiveFrom(UdpSocket &socket, std::span<std::byte> buffer, size_t *received, Endpoint *from = nullptr,
                                 std::chrono::milliseconds timeout = WAIT_FOREVER);

// --- Waiting on several sockets

// One socket to wait on. ready says, after WaitForSockets, whether it is: a listener has a connection to accept, a
// connection or UDP socket has data to receive (or a TCP connection was closed, which Receive then reports).
struct SocketWait {
    const Socket *socket;
    bool ready;
};

// Waits until at least one of sockets is ready, and marks each. TIMED_OUT when none became ready.
[[nodiscard]] Result WaitForSockets(std::span<SocketWait> sockets, std::chrono::milliseconds timeout = WAIT_FOREVER);

// --- Names

// Looks name up with the DNS servers (a dotted address is taken as it is).
[[nodiscard]] Result ResolveHost(const char *name, Ipv4Address *address);

// Asks the DNS server at server for name's address, whatever servers the network is set to (SetDnsServers), and without
// reading or filling the cache of names: for a title that looks some names up at another service's DNS. The question
// is sent again after a second without an answer; TIMED_OUT when none came within timeout, UNKNOWN_HOST when the server
// has no address for the name.
[[nodiscard]] Result ResolveHostThrough(Ipv4Address server, const char *name, Ipv4Address *address,
                                        std::chrono::milliseconds timeout = std::chrono::seconds(5));

}  // namespace xodk::network
