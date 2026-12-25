// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// TCP and UDP sockets (<xodk/network/sockets.hpp>) on lwIP's socket API. Every wait is a poll on the socket with the
// caller's timeout, and the transfer after it does not block (MSG_DONTWAIT), so no call waits longer than asked.

#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <cstring>
#include <xodk/network/sockets.hpp>
#include <xodk/network/tls.hpp>
#include "network/stack_thread.h"
#include <optional>
#include <string_view>
#include <vector>

// lwIP's socket header defines macros with POSIX names (close, send, poll ...); it comes after every other header.
#include <lwip/netdb.h>
#include <lwip/sockets.h>

namespace xodk::network {

// --- Socket handles

// The lwIP descriptor inside a Socket; the one place that reads or changes it.
struct SocketHandle {
    static int Of(const Socket &socket)
    {
        return socket.handle;
    }

    // Closes what socket held and gives it handle.
    static void Replace(Socket &socket, int handle)
    {
        if (socket.handle >= 0)
            lwip_close(socket.handle);
        socket.handle = handle;
    }

    static int Take(Socket &socket)
    {
        int handle = socket.handle;
        socket.handle = -1;
        return handle;
    }
};

Socket::~Socket()
{
    SocketHandle::Replace(*this, -1);
}

Socket::Socket(Socket &&other) noexcept : handle(SocketHandle::Take(other)) {}

Socket &Socket::operator=(Socket &&other) noexcept
{
    if (this != &other)
        SocketHandle::Replace(*this, SocketHandle::Take(other));
    return *this;
}

void Close(Socket &socket)
{
    SocketHandle::Replace(socket, -1);
}

namespace {

// --- Results, addresses and waiting

// The result for lwIP's errno after a failed call.
Result ResultOfError(int error)
{
    switch (error) {
    case EADDRINUSE:
        return Result::ADDRESS_IN_USE;
    case ECONNREFUSED:
        return Result::CONNECTION_REFUSED;
    case ECONNRESET:
    case ECONNABORTED:
    case EPIPE:
        return Result::CONNECTION_RESET;
    case EHOSTUNREACH:
    case ENETUNREACH:
        return Result::UNREACHABLE;
    case ENOMEM:
    case ENOBUFS:
    case ENFILE:
    case EMFILE:
        return Result::OUT_OF_RESOURCES;
    case EINVAL:
    case EBADF:
        return Result::INVALID_ARGUMENT;
    case ETIMEDOUT:
    case EWOULDBLOCK:
        return Result::TIMED_OUT;
    case ENOTCONN:
        return Result::CLOSED;
    default:
        return Result::FAILED;
    }
}

Result LastError()
{
    return ResultOfError(errno);
}

sockaddr_in SocketAddressOf(Endpoint endpoint)
{
    sockaddr_in address{};
    address.sin_len = sizeof(address);
    address.sin_family = AF_INET;
    address.sin_port = lwip_htons(endpoint.port);
    std::memcpy(&address.sin_addr.s_addr, endpoint.address.octets.data(), sizeof(address.sin_addr.s_addr));
    return address;
}

Endpoint EndpointOf(const sockaddr_in &address)
{
    Endpoint endpoint{};
    std::memcpy(endpoint.address.octets.data(), &address.sin_addr.s_addr, sizeof(address.sin_addr.s_addr));
    endpoint.port = lwip_ntohs(address.sin_port);
    return endpoint;
}

// poll's timeout for a std::chrono one: -1 for WAIT_FOREVER, at most INT_MAX milliseconds.
int PollTimeout(std::chrono::milliseconds timeout)
{
    if (timeout < std::chrono::milliseconds::zero())
        return -1;
    return static_cast<int>(std::min<std::chrono::milliseconds::rep>(timeout.count(), INT_MAX));
}

// Waits until handle has events (POLLIN or POLLOUT); also returns when it has an error or was hung up, which the next
// transfer then reports.
Result WaitFor(int handle, short events, std::chrono::milliseconds timeout)
{
    pollfd waited{handle, events, 0};
    int ready = lwip_poll(&waited, 1, PollTimeout(timeout));
    if (ready < 0)
        return LastError();
    return ready == 0 ? Result::TIMED_OUT : Result::SUCCESS;
}

// A new socket of type (SOCK_STREAM, SOCK_DGRAM) into socket, closing what it held.
Result OpenSocket(Socket &socket, int type)
{
    if (!IsStarted())
        return Result::NOT_STARTED;
    int handle = lwip_socket(AF_INET, type, 0);
    if (handle < 0)
        return LastError();
    SocketHandle::Replace(socket, handle);
    return Result::SUCCESS;
}

// Binds socket to port on every address; closes it on failure.
Result BindToPort(Socket &socket, uint16_t port)
{
    sockaddr_in address = SocketAddressOf({ANY_ADDRESS, port});
    if (lwip_bind(SocketHandle::Of(socket), reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0)
        return Result::SUCCESS;
    Result result = LastError();
    Close(socket);
    return result;
}

}  // namespace

const char *DescribeResult(Result result)
{
    switch (result) {
    case Result::SUCCESS:
        return "success";
    case Result::TIMED_OUT:
        return "timed out";
    case Result::CLOSED:
        return "the connection is closed";
    case Result::NOT_STARTED:
        return "the network has not been started";
    case Result::ADDRESS_IN_USE:
        return "the port is in use";
    case Result::CONNECTION_REFUSED:
        return "the connection was refused";
    case Result::CONNECTION_RESET:
        return "the connection was dropped";
    case Result::UNREACHABLE:
        return "the other end cannot be reached";
    case Result::UNKNOWN_HOST:
        return "the name has no address";
    case Result::OUT_OF_RESOURCES:
        return "out of sockets or memory";
    case Result::INVALID_ARGUMENT:
        return "invalid argument";
    case Result::FAILED:
        return "the network call failed";
    }
    return "unknown result";
}

// --- TCP

Result Listen(TcpListener &listener, uint16_t port, int backlog)
{
    Result opened = OpenSocket(listener, SOCK_STREAM);
    if (opened != Result::SUCCESS)
        return opened;
    Result bound = BindToPort(listener, port);
    if (bound != Result::SUCCESS)
        return bound;
    if (lwip_listen(SocketHandle::Of(listener), backlog) == 0)
        return Result::SUCCESS;
    Result result = LastError();
    Close(listener);
    return result;
}

Result Accept(TcpListener &listener, TcpConnection &connection, Endpoint *peer, std::chrono::milliseconds timeout)
{
    if (!listener.IsOpen())
        return Result::CLOSED;
    Result waited = WaitFor(SocketHandle::Of(listener), POLLIN, timeout);
    if (waited != Result::SUCCESS)
        return waited;
    sockaddr_in address{};
    socklen_t length = sizeof(address);
    int handle = lwip_accept(SocketHandle::Of(listener), reinterpret_cast<sockaddr *>(&address), &length);
    if (handle < 0)
        return LastError();
    SocketHandle::Replace(connection, handle);
    if (peer != nullptr)
        *peer = EndpointOf(address);
    return Result::SUCCESS;
}

// Connects without blocking, waits for the connection to be writable within the timeout, then reads the connection's
// outcome and makes the socket blocking again.
Result Connect(TcpConnection &connection, Endpoint remote, std::chrono::milliseconds timeout)
{
    // An address behind a carried interface that its carrier has no destination for: nothing is sent.
    if (IsCarriedAddressUnreachable(remote.address))
        return Result::UNREACHABLE;
    Result opened = OpenSocket(connection, SOCK_STREAM);
    if (opened != Result::SUCCESS)
        return opened;
    int handle = SocketHandle::Of(connection);
    lwip_fcntl(handle, F_SETFL, O_NONBLOCK);
    sockaddr_in address = SocketAddressOf(remote);
    if (lwip_connect(handle, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0 && errno != EINPROGRESS) {
        Result result = LastError();
        Close(connection);
        return result;
    }
    Result waited = WaitFor(handle, POLLOUT, timeout);
    int error = 0;
    socklen_t length = sizeof(error);
    if (waited == Result::SUCCESS && lwip_getsockopt(handle, SOL_SOCKET, SO_ERROR, &error, &length) == 0 && error != 0)
        waited = ResultOfError(error);
    if (waited != Result::SUCCESS) {
        Close(connection);
        return waited;
    }
    lwip_fcntl(handle, F_SETFL, 0);
    return Result::SUCCESS;
}

Result Send(TcpConnection &connection, std::span<const std::byte> data, size_t *sent, std::chrono::milliseconds timeout)
{
    size_t done = 0;
    Result result = connection.IsOpen() ? Result::SUCCESS : Result::CLOSED;
    while (result == Result::SUCCESS && done < data.size()) {
        result = WaitFor(SocketHandle::Of(connection), POLLOUT, timeout);
        if (result != Result::SUCCESS)
            break;
        ssize_t written = lwip_send(SocketHandle::Of(connection), data.data() + done, data.size() - done, MSG_DONTWAIT);
        if (written < 0 && errno != EWOULDBLOCK)
            result = LastError();
        else if (written > 0)
            done += static_cast<size_t>(written);
    }
    if (sent != nullptr)
        *sent = done;
    return result;
}

Result Receive(TcpConnection &connection, std::span<std::byte> buffer, size_t *received, std::chrono::milliseconds timeout)
{
    *received = 0;
    if (!connection.IsOpen())
        return Result::CLOSED;
    Result waited = WaitFor(SocketHandle::Of(connection), POLLIN, timeout);
    if (waited != Result::SUCCESS)
        return waited;
    ssize_t count = lwip_recv(SocketHandle::Of(connection), buffer.data(), buffer.size(), MSG_DONTWAIT);
    if (count < 0)
        return errno == EWOULDBLOCK ? Result::TIMED_OUT : LastError();
    if (count == 0 && !buffer.empty())
        return Result::CLOSED;
    *received = static_cast<size_t>(count);
    return Result::SUCCESS;
}

Result GetPeer(const TcpConnection &connection, Endpoint *peer)
{
    if (!connection.IsOpen())
        return Result::CLOSED;
    sockaddr_in address{};
    socklen_t length = sizeof(address);
    if (lwip_getpeername(SocketHandle::Of(connection), reinterpret_cast<sockaddr *>(&address), &length) != 0)
        return LastError();
    *peer = EndpointOf(address);
    return Result::SUCCESS;
}

// --- UDP

Result Bind(UdpSocket &socket, uint16_t port)
{
    Result opened = OpenSocket(socket, SOCK_DGRAM);
    if (opened != Result::SUCCESS)
        return opened;
    return BindToPort(socket, port);
}

Result SendTo(UdpSocket &socket, Endpoint remote, std::span<const std::byte> data)
{
    if (!socket.IsOpen())
        return Result::CLOSED;
    sockaddr_in address = SocketAddressOf(remote);
    ssize_t written = lwip_sendto(SocketHandle::Of(socket), data.data(), data.size(), 0, reinterpret_cast<const sockaddr *>(&address), sizeof(address));
    return written < 0 ? LastError() : Result::SUCCESS;
}

Result ReceiveFrom(UdpSocket &socket, std::span<std::byte> buffer, size_t *received, Endpoint *from, std::chrono::milliseconds timeout)
{
    *received = 0;
    if (!socket.IsOpen())
        return Result::CLOSED;
    Result waited = WaitFor(SocketHandle::Of(socket), POLLIN, timeout);
    if (waited != Result::SUCCESS)
        return waited;
    sockaddr_in address{};
    socklen_t length = sizeof(address);
    ssize_t count = lwip_recvfrom(SocketHandle::Of(socket), buffer.data(), buffer.size(), MSG_DONTWAIT, reinterpret_cast<sockaddr *>(&address), &length);
    if (count < 0)
        return errno == EWOULDBLOCK ? Result::TIMED_OUT : LastError();
    *received = static_cast<size_t>(count);
    if (from != nullptr)
        *from = EndpointOf(address);
    return Result::SUCCESS;
}

// --- Waiting on several sockets

Result WaitForSockets(std::span<SocketWait> sockets, std::chrono::milliseconds timeout)
{
    std::vector<pollfd> waited;
    waited.reserve(sockets.size());
    for (SocketWait &entry : sockets) {
        entry.ready = false;
        if (entry.socket == nullptr || !entry.socket->IsOpen())
            return Result::INVALID_ARGUMENT;
        waited.push_back({SocketHandle::Of(*entry.socket), POLLIN, 0});
    }
    int ready = lwip_poll(waited.data(), static_cast<nfds_t>(waited.size()), PollTimeout(timeout));
    if (ready < 0)
        return LastError();
    if (ready == 0)
        return Result::TIMED_OUT;
    for (size_t index = 0; index < sockets.size(); index++)
        sockets[index].ready = waited[index].revents != 0;
    return Result::SUCCESS;
}

// --- Names

Result ResolveHost(const char *name, Ipv4Address *address)
{
    if (name == nullptr || address == nullptr)
        return Result::INVALID_ARGUMENT;
    if (!IsStarted())
        return Result::NOT_STARTED;
    addrinfo hints{};
    hints.ai_family = AF_INET;
    addrinfo *found = nullptr;
    int error = lwip_getaddrinfo(name, nullptr, &hints, &found);
    if (error == EAI_MEMORY)
        return Result::OUT_OF_RESOURCES;
    if (error != 0 || found == nullptr)
        return Result::UNKNOWN_HOST;
    *address = EndpointOf(*reinterpret_cast<const sockaddr_in *>(found->ai_addr)).address;
    lwip_freeaddrinfo(found);
    return Result::SUCCESS;
}

// --- A name asked of one DNS server (RFC 1035)

namespace {

constexpr uint16_t DNS_PORT = 53;
// The longest UDP answer (RFC 1035 section 4.2.1) and name (section 2.3.4).
constexpr size_t DNS_MESSAGE_BYTES = 512;
constexpr size_t DNS_NAME_BYTES = 253;
constexpr size_t DNS_HEADER_BYTES = 12;
constexpr uint16_t DNS_TYPE_A = 1;
constexpr uint16_t DNS_CLASS_INTERNET = 1;
// Header flags: the answer bit, the reply code, and "recursion desired" in the question.
constexpr uint16_t DNS_FLAG_ANSWER = 0x8000;
constexpr uint16_t DNS_REPLY_CODE_MASK = 0x000F;
constexpr uint16_t DNS_FLAG_RECURSION_DESIRED = 0x0100;
constexpr std::chrono::milliseconds DNS_RESEND_AFTER{1000};

uint16_t ReadBigEndian16(std::span<const std::byte> message, size_t offset)
{
    return static_cast<uint16_t>(std::to_integer<uint16_t>(message[offset]) << 8 | std::to_integer<uint16_t>(message[offset + 1]));
}

void AppendBigEndian16(std::vector<std::byte> &message, uint16_t value)
{
    message.push_back(static_cast<std::byte>(value >> 8));
    message.push_back(static_cast<std::byte>(value & 0xFF));
}

// The question for name's address with the transaction id; empty when name is not a host name.
std::vector<std::byte> BuildAddressQuestion(std::string_view name, uint16_t id)
{
    std::vector<std::byte> message;
    if (name.empty() || name.size() > DNS_NAME_BYTES)
        return message;
    message.reserve(DNS_HEADER_BYTES + name.size() + 6);
    AppendBigEndian16(message, id);
    AppendBigEndian16(message, DNS_FLAG_RECURSION_DESIRED);
    AppendBigEndian16(message, 1);
    AppendBigEndian16(message, 0);
    AppendBigEndian16(message, 0);
    AppendBigEndian16(message, 0);
    while (!name.empty()) {
        size_t dot = name.find('.');
        std::string_view label = name.substr(0, dot);
        if (label.empty() || label.size() > 63)
            return {};
        message.push_back(static_cast<std::byte>(label.size()));
        for (char character : label)
            message.push_back(static_cast<std::byte>(character));
        name = dot == std::string_view::npos ? std::string_view() : name.substr(dot + 1);
    }
    message.push_back(std::byte{0});
    AppendBigEndian16(message, DNS_TYPE_A);
    AppendBigEndian16(message, DNS_CLASS_INTERNET);
    return message;
}

// The offset after the name at offset (labels, or a pointer to earlier ones, which ends it); 0 when the message ends first.
size_t SkipName(std::span<const std::byte> message, size_t offset)
{
    while (offset < message.size()) {
        auto length = std::to_integer<uint8_t>(message[offset]);
        if (length == 0)
            return offset + 1;
        if ((length & 0xC0) == 0xC0)
            return offset + 2 <= message.size() ? offset + 2 : 0;
        offset += 1 + length;
    }
    return 0;
}

// What an answer to the question with id says: SUCCESS with the first address record (after any aliases, whose records
// the server sends along), UNKNOWN_HOST when it has none, FAILED for a message that is not that answer.
Result ReadAddressAnswer(std::span<const std::byte> message, uint16_t id, Ipv4Address *address)
{
    if (message.size() < DNS_HEADER_BYTES || ReadBigEndian16(message, 0) != id || (ReadBigEndian16(message, 2) & DNS_FLAG_ANSWER) == 0)
        return Result::FAILED;
    if ((ReadBigEndian16(message, 2) & DNS_REPLY_CODE_MASK) != 0)
        return Result::UNKNOWN_HOST;
    size_t offset = DNS_HEADER_BYTES;
    for (uint16_t question = ReadBigEndian16(message, 4); question > 0; question--) {
        offset = SkipName(message, offset);
        if (offset == 0 || offset + 4 > message.size())
            return Result::FAILED;
        offset += 4;
    }
    for (uint16_t answer = ReadBigEndian16(message, 6); answer > 0; answer--) {
        offset = SkipName(message, offset);
        if (offset == 0 || offset + 10 > message.size())
            return Result::FAILED;
        uint16_t type = ReadBigEndian16(message, offset);
        uint16_t recordClass = ReadBigEndian16(message, offset + 2);
        size_t dataBytes = ReadBigEndian16(message, offset + 8);
        offset += 10;
        if (offset + dataBytes > message.size())
            return Result::FAILED;
        if (type == DNS_TYPE_A && recordClass == DNS_CLASS_INTERNET && dataBytes == address->octets.size()) {
            std::memcpy(address->octets.data(), &message[offset], dataBytes);
            return Result::SUCCESS;
        }
        offset += dataBytes;
    }
    return Result::UNKNOWN_HOST;
}

}  // namespace

Result ResolveHostThrough(Ipv4Address server, const char *name, Ipv4Address *address, std::chrono::milliseconds timeout)
{
    if (name == nullptr || address == nullptr || server == ANY_ADDRESS)
        return Result::INVALID_ARGUMENT;
    if (!IsStarted())
        return Result::NOT_STARTED;
    if (std::optional<Ipv4Address> literal = ParseAddress(name)) {
        *address = *literal;
        return Result::SUCCESS;
    }
    uint16_t id = 0;
    if (tls::GenerateRandom(std::as_writable_bytes(std::span(&id, 1))) != tls::Result::SUCCESS)
        return Result::FAILED;
    std::vector<std::byte> question = BuildAddressQuestion(name, id);
    if (question.empty())
        return Result::INVALID_ARGUMENT;
    UdpSocket socket;
    Result bound = Bind(socket, 0);
    if (bound != Result::SUCCESS)
        return bound;
    Endpoint remote{server, DNS_PORT};
    auto deadline = std::chrono::steady_clock::now() + timeout;
    auto resendAt = std::chrono::steady_clock::now();
    std::array<std::byte, DNS_MESSAGE_BYTES> answer;
    for (;;) {
        auto now = std::chrono::steady_clock::now();
        if (now >= deadline)
            return Result::TIMED_OUT;
        if (now >= resendAt) {
            Result sent = SendTo(socket, remote, question);
            if (sent != Result::SUCCESS)
                return sent;
            resendAt = now + DNS_RESEND_AFTER;
        }
        auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(std::min(deadline, resendAt) - now) + std::chrono::milliseconds(1);
        size_t received = 0;
        Endpoint from{};
        Result got = ReceiveFrom(socket, answer, &received, &from, wait);
        if (got == Result::TIMED_OUT)
            continue;
        if (got != Result::SUCCESS)
            return got;
        if (from.address != server || from.port != DNS_PORT)
            continue;
        Result read = ReadAddressAnswer(std::span(answer.data(), received), id, address);
        if (read != Result::FAILED)
            return read;
    }
}

}  // namespace xodk::network
