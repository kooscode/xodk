// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The standard socket functions as POSIX code uses them: addresses as text, names, TCP and UDP to the PC's echo
// servers and over the loopback, non-blocking connects with select() and poll(), time-outs, options, descriptors
// shared with close(), read(), write(), fcntl() and ioctl(), and the errors.

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <format>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include "checks.hpp"

namespace tests::network {

namespace {

sockaddr_in AddressOf(const char *text, uint16_t port)
{
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    inet_pton(AF_INET, text, &address.sin_addr);
    return address;
}

const sockaddr *Generic(const sockaddr_in &address)
{
    return reinterpret_cast<const sockaddr *>(&address);
}

long long MillisecondsSince(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
}

// --- Addresses as text

void TestAddressText()
{
    in_addr address{};
    Check(inet_pton(AF_INET, "192.0.2.10", &address) == 1 && address.s_addr == htonl(0xC000020A), "inet_pton IPv4", "192.0.2.10");
    Check(inet_pton(AF_INET, "1.2.3", &address) == 0 && inet_pton(AF_INET, "256.1.1.1", &address) == 0, "inet_pton refuses", "1.2.3, 256.1.1.1");
    char text[INET6_ADDRSTRLEN];
    address.s_addr = htonl(0x0A000202);
    Check(std::strcmp(inet_ntop(AF_INET, &address, text, sizeof(text)), "10.0.2.2") == 0, "inet_ntop IPv4", text);
    Check(inet_addr("10.1") == htonl(0x0A000001) && inet_addr("0x7f.1") == htonl(0x7F000001) && inet_addr("x") == INADDR_NONE,
          "inet_addr shortened forms", "10.1, 0x7f.1, x");
    Check(std::strcmp(inet_ntoa(address), "10.0.2.2") == 0, "inet_ntoa", inet_ntoa(address));
    in6_addr ipv6{};
    bool read = inet_pton(AF_INET6, "2001:db8::ff00:42:8329", &ipv6) == 1;
    Check(read && std::strcmp(inet_ntop(AF_INET6, &ipv6, text, sizeof(text)), "2001:db8::ff00:42:8329") == 0, "IPv6 text both ways", text);
    inet_pton(AF_INET6, "::ffff:10.0.2.2", &ipv6);
    Check(IN6_IS_ADDR_V4MAPPED(&ipv6) && std::strcmp(inet_ntop(AF_INET6, &ipv6, text, sizeof(text)), "::ffff:10.0.2.2") == 0,
          "IPv6 mapped IPv4", text);
    // The two constant addresses a title names when it binds: both link, and read as "::" and "::1".
    in6_addr wildcard = in6addr_any;
    in6_addr loopback = in6addr_loopback;
    bool anyIsZero = std::strcmp(inet_ntop(AF_INET6, &wildcard, text, sizeof(text)), "::") == 0;
    char loopbackText[INET6_ADDRSTRLEN];
    Check(anyIsZero && std::strcmp(inet_ntop(AF_INET6, &loopback, loopbackText, sizeof(loopbackText)), "::1") == 0, "in6addr_any and in6addr_loopback",
          loopbackText);
    Check(inet_ntop(AF_INET, &address, text, 4) == nullptr && errno == ENOSPC, "inet_ntop too small", "ENOSPC");
    Check(htons(0x1234) == 0x3412 && ntohl(htonl(0xDEADBEEF)) == 0xDEADBEEF, "byte order", "");
}

// --- Names

void TestNames()
{
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo *found = nullptr;
    int error = getaddrinfo("10.0.2.2", "http", &hints, &found);
    bool numeric = error == 0 && found != nullptr && found->ai_family == AF_INET && found->ai_addrlen == sizeof(sockaddr_in) &&
                   reinterpret_cast<sockaddr_in *>(found->ai_addr)->sin_port == htons(80) && found->ai_protocol == IPPROTO_TCP;
    Check(numeric, "getaddrinfo numeric with a service name", error == 0 ? "port 80" : gai_strerror(error));
    freeaddrinfo(found);

    found = nullptr;
    error = getaddrinfo("localhost", "8080", nullptr, &found);
    int answers = 0;
    for (addrinfo *answer = found; answer != nullptr; answer = answer->ai_next)
        answers++;
    Check(error == 0 && answers == 2 && reinterpret_cast<sockaddr_in *>(found->ai_addr)->sin_addr.s_addr == htonl(INADDR_LOOPBACK),
          "getaddrinfo localhost (TCP and UDP answers)", std::format("{} answers", answers));
    freeaddrinfo(found);

    hints = addrinfo{};
    hints.ai_flags = AI_PASSIVE;
    hints.ai_socktype = SOCK_DGRAM;
    found = nullptr;
    error = getaddrinfo(nullptr, "5000", &hints, &found);
    Check(error == 0 && reinterpret_cast<sockaddr_in *>(found->ai_addr)->sin_addr.s_addr == htonl(INADDR_ANY), "getaddrinfo passive", "");
    freeaddrinfo(found);

    hints = addrinfo{};
    hints.ai_family = AF_INET6;
    Check(getaddrinfo("localhost", nullptr, &hints, &found) == EAI_FAMILY, "getaddrinfo IPv6 (parked)", "EAI_FAMILY");
    hints = addrinfo{};
    hints.ai_flags = AI_NUMERICHOST;
    Check(getaddrinfo("example.com", nullptr, &hints, &found) == EAI_NONAME, "getaddrinfo AI_NUMERICHOST", "EAI_NONAME");
    Check(getaddrinfo("10.0.2.2", "no-such-service", nullptr, &found) == EAI_SERVICE, "getaddrinfo unknown service", "EAI_SERVICE");

    found = nullptr;
    auto started = std::chrono::steady_clock::now();
    error = getaddrinfo("example.com", "443", nullptr, &found);
    if (error == 0) {
        char text[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in *>(found->ai_addr)->sin_addr, text, sizeof(text));
        Check(true, "getaddrinfo by DNS", std::format("example.com is {} ({} ms)", text, MillisecondsSince(started)));
        freeaddrinfo(found);
    } else {
        Skip("getaddrinfo by DNS", std::format("example.com: {} (error {}, {} ms; no DNS through xemu?)", gai_strerror(error), error, MillisecondsSince(started)));
    }
    error = getaddrinfo("no-such-name.invalid", nullptr, nullptr, &found);
    Check(error != 0, "getaddrinfo of a name that does not exist", gai_strerror(error));

    hostent *host = gethostbyname("localhost");
    Check(host != nullptr && host->h_addrtype == AF_INET && host->h_length == 4 &&
              reinterpret_cast<in_addr *>(host->h_addr_list[0])->s_addr == htonl(INADDR_LOOPBACK),
          "gethostbyname localhost", host != nullptr ? host->h_name : hstrerror(h_errno));

    sockaddr_in address = AddressOf("10.0.2.2", 443);
    char hostText[NI_MAXHOST];
    char serviceText[NI_MAXSERV];
    error = getnameinfo(Generic(address), sizeof(address), hostText, sizeof(hostText), serviceText, sizeof(serviceText), 0);
    Check(error == 0 && std::strcmp(hostText, "10.0.2.2") == 0 && std::strcmp(serviceText, "https") == 0, "getnameinfo",
          std::format("{} {}", hostText, serviceText));
    servent *service = getservbyname("http", "tcp");
    Check(service != nullptr && ntohs(static_cast<uint16_t>(service->s_port)) == 80, "getservbyname", "http");
    char name[64];
    Check(gethostname(name, sizeof(name)) == 0 && name[0] != '\0', "gethostname", name);
}

// --- TCP to the PC

void TestTcpEcho()
{
    int connection = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in echo = AddressOf(HOST_ADDRESS, ECHO_PORT);
    Check(connect(connection, Generic(echo), sizeof(echo)) == 0, "connect to the PC", std::format("{}:{}", HOST_ADDRESS, ECHO_PORT));
    const char message[] = "XODK standard sockets";
    Check(write(connection, message, sizeof(message)) == static_cast<ssize_t>(sizeof(message)), "write() on a socket", "");
    char reply[sizeof(message)] = {};
    ssize_t total = 0;
    while (total < static_cast<ssize_t>(sizeof(reply))) {
        ssize_t count = read(connection, reply + total, sizeof(reply) - static_cast<size_t>(total));
        if (count <= 0)
            break;
        total += count;
    }
    Check(total == static_cast<ssize_t>(sizeof(message)) && std::memcmp(reply, message, sizeof(message)) == 0, "read() echo", reply);

    sockaddr_in peer{};
    socklen_t length = sizeof(peer);
    Check(getpeername(connection, reinterpret_cast<sockaddr *>(&peer), &length) == 0 && peer.sin_port == htons(ECHO_PORT) &&
              length == sizeof(peer),
          "getpeername", "");
    sockaddr_in local{};
    length = sizeof(local);
    Check(getsockname(connection, reinterpret_cast<sockaddr *>(&local), &length) == 0 && local.sin_port != 0, "getsockname",
          std::format("port {}", ntohs(local.sin_port)));

    struct stat status{};
    Check(fstat(connection, &status) == 0 && S_ISSOCK(status.st_mode), "fstat says socket", "");
    Check(close(connection) == 0, "close() a socket", "");
    Check(close(connection) == -1 && errno == EBADF, "close() twice", "EBADF");
}

// A bigger transfer, MSG_WAITALL: 32 KB, sent before any is read back, so it must fit the echo's way back (the console's
// receive window, 64 KB) while the send is still going.
void TestBigTransfer()
{
    int connection = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in echo = AddressOf(HOST_ADDRESS, ECHO_PORT);
    connect(connection, Generic(echo), sizeof(echo));
    std::string block(32 * 1024, 'x');
    for (size_t index = 0; index < block.size(); index++)
        block[index] = static_cast<char>(index * 7);
    auto started = std::chrono::steady_clock::now();
    ssize_t sent = send(connection, block.data(), block.size(), 0);
    std::string back(block.size(), '\0');
    ssize_t received = recv(connection, back.data(), back.size(), MSG_WAITALL);
    Check(sent == static_cast<ssize_t>(block.size()) && received == sent && back == block, "32 KB echo with MSG_WAITALL",
          std::format("sent {}, received {}, errno {}, {} ms", sent, received, errno, MillisecondsSince(started)));
    close(connection);
}

// Closing a connection whose data was never read resets it; the network must carry on.
void TestCloseUnread()
{
    int connection = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in echo = AddressOf(HOST_ADDRESS, ECHO_PORT);
    connect(connection, Generic(echo), sizeof(echo));
    std::string block(8 * 1024, 'u');
    send(connection, block.data(), block.size(), 0);
    pollfd waited{connection, POLLIN, 0};
    poll(&waited, 1, 3000);
    usleep(300000);
    close(connection);
    int again = socket(AF_INET, SOCK_STREAM, 0);
    timeval timeout{3, 0};
    setsockopt(again, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    char reply[4] = {};
    bool connected = connect(again, Generic(echo), sizeof(echo)) == 0;
    bool echoed = connected && send(again, "next", 4, 0) == 4 && recv(again, reply, sizeof(reply), MSG_WAITALL) == 4;
    Check(echoed && std::memcmp(reply, "next", 4) == 0, "a connection after one closed with unread data",
          std::format("connected {}, errno {}", connected, errno));
    close(again);
}

// --- Non-blocking connects, select and poll

void TestNonBlocking()
{
    // Refused: select() reports it writable, SO_ERROR says ECONNREFUSED.
    int refused = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    Check((fcntl(refused, F_GETFL) & O_NONBLOCK) != 0, "SOCK_NONBLOCK", "");
    sockaddr_in closed = AddressOf(HOST_ADDRESS, CLOSED_PORT);
    int connected = connect(refused, Generic(closed), sizeof(closed));
    Check(connected == -1 && errno == EINPROGRESS, "non-blocking connect", "EINPROGRESS");
    fd_set writable;
    FD_ZERO(&writable);
    FD_SET(refused, &writable);
    timeval timeout{5, 0};
    int ready = select(refused + 1, nullptr, &writable, nullptr, &timeout);
    int error = 0;
    socklen_t length = sizeof(error);
    getsockopt(refused, SOL_SOCKET, SO_ERROR, &error, &length);
    Check(ready == 1 && FD_ISSET(refused, &writable) && error == ECONNREFUSED, "select on a refused connect",
          std::format("ready {}, SO_ERROR {}", ready, error));
    close(refused);

    // Accepted: poll() POLLOUT, then data back with POLLIN.
    int connection = socket(AF_INET, SOCK_STREAM, 0);
    int flags = fcntl(connection, F_GETFL);
    Check(fcntl(connection, F_SETFL, flags | O_NONBLOCK) == 0, "fcntl O_NONBLOCK", "");
    sockaddr_in echo = AddressOf(HOST_ADDRESS, ECHO_PORT);
    connect(connection, Generic(echo), sizeof(echo));
    pollfd waited{connection, POLLOUT, 0};
    ready = poll(&waited, 1, 5000);
    error = -1;
    getsockopt(connection, SOL_SOCKET, SO_ERROR, &error, &length);
    Check(ready == 1 && (waited.revents & POLLOUT) != 0 && error == 0, "poll on a connect", std::format("revents {:#x}", waited.revents));
    char buffer[16];
    Check(recv(connection, buffer, sizeof(buffer), 0) == -1 && (errno == EWOULDBLOCK || errno == EAGAIN), "recv would block", "EWOULDBLOCK");
    send(connection, "poll", 4, 0);
    waited = pollfd{connection, POLLIN, 0};
    ready = poll(&waited, 1, 5000);
    int available = 0;
    // The echo may come in pieces; poll says at least one byte is there.
    Check(ready == 1 && (waited.revents & POLLIN) != 0 && ioctl(connection, FIONREAD, &available) == 0 && available > 0,
          "poll POLLIN and FIONREAD", std::format("{} bytes", available));
    Check(recv(connection, buffer, 4, MSG_PEEK) > 0 && recv(connection, buffer, sizeof(buffer), 0) > 0, "MSG_PEEK then recv", "");
    int off = 0;
    Check(ioctl(connection, FIONBIO, &off) == 0 && (fcntl(connection, F_GETFL) & O_NONBLOCK) == 0, "ioctl FIONBIO clears O_NONBLOCK", "");
    Check(recv(connection, buffer, sizeof(buffer), MSG_DONTWAIT) == -1 && errno == EWOULDBLOCK, "MSG_DONTWAIT", "");
    close(connection);

    // A file is always ready for select().
    int file = open("D:\\default.xbe", O_RDONLY);
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(file, &readable);
    timeval none{0, 0};
    Check(file >= 0 && select(file + 1, &readable, nullptr, nullptr, &none) == 1, "select on a file", "always ready");
    Check(recv(file, buffer, 1, 0) == -1 && errno == ENOTSOCK, "recv on a file", "ENOTSOCK");
    close(file);
}

// --- Time-outs and options

void TestOptions()
{
    int connection = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in silent = AddressOf(HOST_ADDRESS, SILENT_PORT);
    connect(connection, Generic(silent), sizeof(silent));
    timeval timeout{0, 300000};
    Check(setsockopt(connection, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0, "SO_RCVTIMEO set", "300 ms");
    timeval read{};
    socklen_t length = sizeof(read);
    Check(getsockopt(connection, SOL_SOCKET, SO_RCVTIMEO, &read, &length) == 0 && read.tv_sec == 0 && read.tv_usec == 300000,
          "SO_RCVTIMEO read back", std::format("{} us", static_cast<long>(read.tv_usec)));
    char buffer[8];
    auto started = std::chrono::steady_clock::now();
    ssize_t count = recv(connection, buffer, sizeof(buffer), 0);
    long long waited = MillisecondsSince(started);
    Check(count == -1 && (errno == EWOULDBLOCK || errno == EAGAIN) && waited >= 250 && waited < 2000, "recv times out",
          std::format("{} ms, errno {}", waited, errno));
    Check(setsockopt(connection, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) == 0, "SO_SNDTIMEO", "");

    int on = 1;
    int value = 0;
    length = sizeof(value);
    Check(setsockopt(connection, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on)) == 0 &&
              getsockopt(connection, IPPROTO_TCP, TCP_NODELAY, &value, &length) == 0 && value != 0,
          "TCP_NODELAY", "");
    Check(setsockopt(connection, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on)) == 0, "SO_KEEPALIVE", "");
    int idle = 30;
    Check(setsockopt(connection, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle)) == 0, "TCP_KEEPIDLE", "");
    linger lingering{1, 0};
    Check(setsockopt(connection, SOL_SOCKET, SO_LINGER, &lingering, sizeof(lingering)) == 0, "SO_LINGER", "");
    int bytes = 8192;
    Check(setsockopt(connection, SOL_SOCKET, SO_RCVBUF, &bytes, sizeof(bytes)) == 0, "SO_RCVBUF", "");
    length = sizeof(value);
    Check(setsockopt(connection, SOL_SOCKET, SO_SNDBUF, &bytes, sizeof(bytes)) == 0 &&
              getsockopt(connection, SOL_SOCKET, SO_SNDBUF, &value, &length) == 0 && value > 0,
          "SO_SNDBUF", std::format("{} bytes", value));
    length = sizeof(value);
    Check(getsockopt(connection, SOL_SOCKET, SO_TYPE, &value, &length) == 0 && value == SOCK_STREAM, "SO_TYPE", "");
    Check(setsockopt(connection, SOL_SOCKET, 0x7777, &on, sizeof(on)) == -1 && errno == ENOPROTOOPT, "unknown option", "ENOPROTOOPT");
    Check(shutdown(connection, SHUT_RDWR) == 0, "shutdown", "");
    close(connection);

    int datagram = socket(AF_INET, SOCK_DGRAM, 0);
    Check(setsockopt(datagram, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on)) == 0, "SO_BROADCAST", "");
    Check(setsockopt(datagram, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) == 0, "SO_REUSEADDR", "");
    close(datagram);
}

// --- UDP

void TestUdp()
{
    int datagram = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in echo = AddressOf(HOST_ADDRESS, UDP_ECHO_PORT);
    const char message[] = "XODK datagram";
    Check(sendto(datagram, message, sizeof(message), 0, Generic(echo), sizeof(echo)) == static_cast<ssize_t>(sizeof(message)),
          "sendto the PC", "");
    pollfd waited{datagram, POLLIN, 0};
    char reply[64] = {};
    sockaddr_in from{};
    socklen_t length = sizeof(from);
    ssize_t count = poll(&waited, 1, 3000) == 1 ? recvfrom(datagram, reply, sizeof(reply), 0, reinterpret_cast<sockaddr *>(&from), &length) : -1;
    Check(count == static_cast<ssize_t>(sizeof(message)) && std::memcmp(reply, message, sizeof(message)) == 0 && from.sin_port == echo.sin_port,
          "recvfrom the PC", reply);
    close(datagram);
}

// --- The loopback

void TestLoopback()
{
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    int on = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    sockaddr_in local = AddressOf("127.0.0.1", 0);
    bool listening = bind(listener, Generic(local), sizeof(local)) == 0 && listen(listener, SOMAXCONN) == 0;
    socklen_t length = sizeof(local);
    getsockname(listener, reinterpret_cast<sockaddr *>(&local), &length);
    Check(listening && local.sin_port != 0, "listen on the loopback", std::format("port {}", ntohs(local.sin_port)));
    int value = 0;
    length = sizeof(value);
    Check(getsockopt(listener, SOL_SOCKET, SO_ACCEPTCONN, &value, &length) == 0 && value != 0, "SO_ACCEPTCONN", "");

    int client = socket(AF_INET, SOCK_STREAM, 0);
    bool connected = connect(client, Generic(local), sizeof(local)) == 0;
    sockaddr_in peer{};
    length = sizeof(peer);
    int accepted = accept(listener, reinterpret_cast<sockaddr *>(&peer), &length);
    char peerText[INET_ADDRSTRLEN] = {};
    inet_ntop(AF_INET, &peer.sin_addr, peerText, sizeof(peerText));
    // lwIP sends the loopback through the NIC's interface, so the peer may show as the console's own address.
    Check(connected && accepted >= 0, "connect and accept on the loopback",
          std::format("descriptor {}, peer {}", accepted, peerText));
    send(client, "loop", 4, 0);
    char buffer[8] = {};
    Check(recv(accepted, buffer, 4, MSG_WAITALL) == 4 && std::memcmp(buffer, "loop", 4) == 0, "loopback data", "");
    shutdown(client, SHUT_WR);
    Check(recv(accepted, buffer, sizeof(buffer), 0) == 0, "shutdown(SHUT_WR) ends the peer's stream", "recv 0");
    close(client);
    close(accepted);
    close(listener);

    int first = socket(AF_INET, SOCK_DGRAM, 0);
    int second = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in firstAddress = AddressOf("127.0.0.1", 0);
    bind(first, Generic(firstAddress), sizeof(firstAddress));
    length = sizeof(firstAddress);
    getsockname(first, reinterpret_cast<sockaddr *>(&firstAddress), &length);
    sendto(second, "udp", 3, 0, Generic(firstAddress), sizeof(firstAddress));
    timeval timeout{2, 0};
    setsockopt(first, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    Check(recvfrom(first, buffer, sizeof(buffer), 0, nullptr, nullptr) == 3, "UDP over the loopback", "");
    close(first);
    close(second);
}

// A waiting send on an ordinary socket whose time-out runs out with nothing sent ends as POSIX has it, with
// EWOULDBLOCK: only a socket connected to another console's secure address answers ETIMEDOUT (tests/live_sessions).
void TestSendTimeout()
{
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in local = AddressOf("127.0.0.1", 0);
    bool listening = bind(listener, Generic(local), sizeof(local)) == 0 && listen(listener, 1) == 0;
    socklen_t length = sizeof(local);
    getsockname(listener, reinterpret_cast<sockaddr *>(&local), &length);
    int client = socket(AF_INET, SOCK_STREAM, 0);
    bool connected = listening && connect(client, Generic(local), sizeof(local)) == 0;
    timeval timeout{1, 0};
    setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    // The listener never accepts, so nobody reads: the buffers fill, and the next send waits out its time.
    static char block[4096] = {};
    size_t queued = 0;
    ssize_t last = 0;
    int lastError = 0;
    long long waited = 0;
    auto filling = std::chrono::steady_clock::now();
    while (connected && MillisecondsSince(filling) < 60000) {
        auto started = std::chrono::steady_clock::now();
        last = send(client, block, sizeof(block), 0);
        lastError = errno;
        waited = MillisecondsSince(started);
        if (last < 0)
            break;
        queued += static_cast<size_t>(last);
    }
    Check(connected && queued > 0 && last == -1 && lastError == EWOULDBLOCK && waited >= 900 && waited < 3000,
          "a waiting send whose time-out runs out would block", std::format("{} bytes taken, then {} with errno {} after {} ms", queued, last,
                                                                              lastError, waited));
    close(client);
    close(listener);
}

// --- Errors

void TestErrors()
{
    Check(socket(AF_INET6, SOCK_STREAM, 0) == -1 && errno == EAFNOSUPPORT, "IPv6 socket (parked)", "EAFNOSUPPORT");
    Check(socket(AF_INET, 99, 0) == -1 && errno == ESOCKTNOSUPPORT, "unknown socket type", "ESOCKTNOSUPPORT");
    Check(send(STDOUT_FILENO, "x", 1, 0) == -1 && errno == ENOTSOCK, "send on the console's output", "ENOTSOCK");
    Check(listen(200, 1) == -1 && errno == EBADF, "listen on a closed descriptor", "EBADF");
    int connection = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in6 ipv6{};
    ipv6.sin6_family = AF_INET6;
    Check(connect(connection, reinterpret_cast<sockaddr *>(&ipv6), sizeof(ipv6)) == -1 && errno == EAFNOSUPPORT, "connect to IPv6",
          "EAFNOSUPPORT");
    close(connection);
}

}  // namespace

void TestPosixSockets()
{
    TestAddressText();
    TestNames();
    TestLoopback();
    TestSendTimeout();
    TestErrors();
    if (!HostServersReachable()) {
        Skip("sockets to the PC", "host_servers.py is not running");
        return;
    }
    TestTcpEcho();
    TestCloseUnread();
    TestNonBlocking();
    TestOptions();
    TestUdp();
    TestBigTransfer();
}

}  // namespace tests::network
