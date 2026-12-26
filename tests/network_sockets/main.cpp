// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The network test: starting the network (on first use by socket(), again after Shutdown, a retry after a failed start,
// and in a title launched by one that left the network running), the standard socket functions (posix_checks.cpp), the
// Winsock names (winsock_checks.cpp), TLS and HTTPS against the PC's servers (tls_checks.cpp, host_servers.py), RSA with
// a public key on the title's random generator (rsa_checks.cpp) and the speed of the ciphers and key exchanges
// (cryptography_benchmark.cpp). Each check prints PASS or FAIL to the debug
// output ("network_sockets: PASS ..."); checks that need the PC print SKIP without it. Runs: with xemu's nat network
// and host_servers.py (everything), with no network or no DHCP server (the failed start and its retry). After the full
// run the title launches itself, leaving the network running as a title that does not stop it does, and the second run
// checks that the network starts again.

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <system_error>
#include <unistd.h>
#include <xodk.hpp>
#include <xodk/network/tls.h>

#include "checks.hpp"
#include "test_status.hpp"

namespace status = tests::status;
namespace network = xodk::network;

namespace tests::network {

namespace {

int failures = 0;

// The launch data the first run gives the second.
constexpr char SECOND_RUN_MARK[] = "XODK network test: second run";

void Report(status::Verdict verdict, const char *word, const std::string &check, const std::string &detail)
{
    status::Report(verdict, "network_sockets: %s %s %s\n", word, check.c_str(), detail.c_str());
}

}  // namespace

void Check(bool passed, const std::string &check, const std::string &detail)
{
    if (!passed)
        failures++;
    Report(passed ? status::Verdict::PASS : status::Verdict::FAIL, passed ? "PASS" : "FAIL", check, detail);
}

void Info(const std::string &check, const std::string &detail)
{
    Report(status::Verdict::INFO, "INFO", check, detail);
}

void Skip(const std::string &check, const std::string &detail)
{
    Report(status::Verdict::SKIP, "SKIP", check, detail);
}

bool HostServersReachable()
{
    static int reachable = -1;
    if (reachable >= 0)
        return reachable == 1;
    int connection = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(ECHO_PORT);
    address.sin_addr.s_addr = inet_addr(HOST_ADDRESS);
    timeval timeout{3, 0};
    setsockopt(connection, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    char reply[4] = {};
    bool connected = connect(connection, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0;
    reachable = connected && send(connection, "ping", 4, 0) == 4 && recv(connection, reply, sizeof(reply), MSG_WAITALL) == 4 &&
                        std::memcmp(reply, "ping", 4) == 0
                    ? 1
                    : 0;
    close(connection);
    return reachable == 1;
}

}  // namespace tests::network

// The network stack's own pieces TestDatagramsToNewAddress needs (lwIP's netif.h and etharp.h, and the stack's lock of
// src/network/lwip_port): the test forgets the Ethernet addresses the stack has learnt and holds the stack still.
extern "C" {
struct netif;
extern struct netif *netif_default;
void etharp_cleanup_netif(struct netif *interface);
void xodk_lwip_lock_core(void);
void xodk_lwip_unlock_core(void);
}

namespace {

using namespace tests::network;

// --- Starting the network

// Without a network (xemu's --no-net) or a DHCP server: a failed start leaves nothing running, so a retry gives a
// result again (it used to stop the title at an assertion), and socket() reports the network down.
void TestFailedStart()
{
    status::Begin("a failed start and its retry");
    network::InitializeResult first = network::Initialize(nullptr);
    Check(first != network::InitializeResult::SUCCESS, "start without a network", network::DescribeInitializeResult(first));
    network::InitializeResult retry = network::Initialize(nullptr);
    Check(retry == first, "retry after a failed start", network::DescribeInitializeResult(retry));
    Check(!network::IsStarted(), "not started after failures", "");
    errno = 0;
    int descriptor = socket(AF_INET, SOCK_STREAM, 0);
    Check(descriptor < 0 && errno == ENETDOWN, "socket() without a network", std::format("{} errno {}", descriptor, errno));
    if (descriptor >= 0)
        close(descriptor);
}

// The network starts on the first socket(), a later Initialize returns SUCCESS, and it starts again after Shutdown.
// False when it did not start (no network).
bool TestStart()
{
    status::Begin("starting the network");
    Check(!network::IsStarted(), "not started at first", "");
    errno = 0;
    int descriptor = socket(AF_INET, SOCK_STREAM, 0);
    if (descriptor < 0) {
        Info("socket() starts the network", std::format("no network: errno {}", errno));
        return false;
    }
    Check(network::IsStarted() && descriptor >= 3, "socket() starts the network", std::format("descriptor {}", descriptor));
    close(descriptor);
    network::InitializeResult again = network::Initialize(nullptr);
    Check(again == network::InitializeResult::SUCCESS, "Initialize while running", network::DescribeInitializeResult(again));
    auto stopping = std::chrono::steady_clock::now();
    network::Shutdown(true);
    long long stopped = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - stopping).count();
    Check(!network::IsStarted(), "Shutdown stops it", "");
    Check(stopped < 250, "Shutdown releasing the lease returns quickly", std::format("{} ms", stopped));
    network::InitializeResult restarted = network::Initialize(nullptr);
    network::InterfaceAddresses addresses = network::GetAddresses();
    Check(restarted == network::InitializeResult::SUCCESS && addresses.address != network::ANY_ADDRESS, "start after Shutdown",
          std::format("{}, address {}", network::DescribeInitializeResult(restarted), network::FormatAddress(addresses.address)));
    Info("DNS servers", std::format("{} and {}", network::FormatAddress(addresses.primaryDns), network::FormatAddress(addresses.secondaryDns)));
    return restarted == network::InitializeResult::SUCCESS;
}

// The second run: the first left the NIC running when it launched this one.
void TestStartAfterNetworkTitle()
{
    status::Begin("starting after a network title");
    network::InitializeResult started = network::Initialize(nullptr);
    network::InterfaceAddresses addresses = network::GetAddresses();
    Check(started == network::InitializeResult::SUCCESS, "start after a title that left the network running",
          std::format("{}, address {}", network::DescribeInitializeResult(started), network::FormatAddress(addresses.address)));
    if (started == network::InitializeResult::SUCCESS)
        Check(HostServersReachable(), "echo after the relaunch", HOST_ADDRESS);
}

// The DNS servers set while the network runs, DHCP's coming back when the title's are taken away, and a name asked of
// one server (xemu's nat network answers DNS at 10.0.2.3 and nothing listens on the PC's port 53).
long long MillisecondsSince(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
}

// Two datagrams sent back to back to an address of the console's own network whose Ethernet address the stack does
// not know: the stack keeps both until the address answers its ARP request (it used to keep the later one alone,
// which cost a pair of packets to a console not sent to before its first). Two name queries go to xemu's DNS server
// at 10.0.2.3, which answers each. The stack's lock is held over both sends, as SDK code that sends a pair on the
// stack's thread holds it: the ARP reply, which xemu gives at once, is then handled after the second send, as on a
// real network.
void TestDatagramsToNewAddress()
{
    network::InterfaceAddresses addresses = network::GetAddresses();
    if (addresses.primaryDns == network::ANY_ADDRESS) {
        Skip("datagrams to a new address", "the network has no DNS server to answer them");
        return;
    }
    // A query for the A record of "example.com", recursion desired; the first two bytes are the query's id.
    static constexpr std::array<uint8_t, 29> QUERY = {0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 7, 'e', 'x', 'a', 'm', 'p',
                                                      'l', 'e', 3, 'c', 'o', 'm', 0, 0, 1, 0, 1};
    network::UdpSocket socket;
    bool sent = network::Bind(socket, 0) == network::Result::SUCCESS;
    xodk_lwip_lock_core();
    etharp_cleanup_netif(netif_default);
    for (uint8_t id = 1; id <= 2 && sent; id++) {
        std::array<uint8_t, QUERY.size()> query = QUERY;
        query[1] = id;
        sent = network::SendTo(socket, {addresses.primaryDns, 53}, std::as_bytes(std::span(query))) == network::Result::SUCCESS;
    }
    xodk_lwip_unlock_core();
    std::array<bool, 3> answered{};
    auto start = std::chrono::steady_clock::now();
    while (sent && !(answered[1] && answered[2]) && MillisecondsSince(start) < 4000) {
        std::array<std::byte, 512> reply;
        size_t size = 0;
        if (network::ReceiveFrom(socket, reply, &size, nullptr, std::chrono::milliseconds(500)) == network::Result::SUCCESS && size >= 2 &&
            (reply[1] == std::byte{1} || reply[1] == std::byte{2}))
            answered[std::to_integer<size_t>(reply[1])] = true;
    }
    network::Close(socket);
    if (sent && !answered[1] && !answered[2]) {
        Skip("datagrams to a new address", std::format("{} answers no name query (no DNS through xemu?)", network::FormatAddress(addresses.primaryDns)));
        return;
    }
    Check(sent && answered[1] && answered[2], "two datagrams sent back to back to an address whose Ethernet address is not known both arrive",
          std::format("to {}: the first {}, the second {}", network::FormatAddress(addresses.primaryDns), answered[1] ? "answered" : "not answered",
                      answered[2] ? "answered" : "not answered"));
}

void TestNameServers()
{
    network::InterfaceAddresses before = network::GetAddresses();
    Info("DNS servers at the start", std::format("{} and {}, {}", network::FormatAddress(before.primaryDns),
                                                 network::FormatAddress(before.secondaryDns), before.usesDhcp ? "DHCP" : "static"));
    network::Ipv4Address first{{192, 0, 2, 1}};
    network::Ipv4Address second{{192, 0, 2, 2}};
    bool set = network::SetDnsServers(first, second);
    network::InterfaceAddresses changed = network::GetAddresses();
    Check(set && changed.primaryDns == first && changed.secondaryDns == second, "SetDnsServers while running",
          std::format("{} and {}", network::FormatAddress(changed.primaryDns), network::FormatAddress(changed.secondaryDns)));
    // ANY_ADDRESS is the server the network started with: the console's settings' where they name one, else DHCP's.
    bool half = network::SetDnsServers(first, network::ANY_ADDRESS);
    network::InterfaceAddresses mixed = network::GetAddresses();
    Check(half && mixed.primaryDns == first && mixed.secondaryDns == before.secondaryDns, "ANY_ADDRESS for one server keeps the start's",
          std::format("{} and {}", network::FormatAddress(mixed.primaryDns), network::FormatAddress(mixed.secondaryDns)));
    bool restored = network::SetDnsServers(network::ANY_ADDRESS, network::ANY_ADDRESS);
    network::InterfaceAddresses after = network::GetAddresses();
    Check(restored && after.primaryDns == before.primaryDns && after.secondaryDns == before.secondaryDns,
          "the servers the network started with come back",
          std::format("{} and {}", network::FormatAddress(after.primaryDns), network::FormatAddress(after.secondaryDns)));
    network::ClearNameCache();
    network::Ipv4Address address{};
    network::Result literal = network::ResolveHostThrough(before.primaryDns, "192.0.2.7", &address);
    Check(literal == network::Result::SUCCESS && address == network::Ipv4Address{{192, 0, 2, 7}}, "ResolveHostThrough takes a dotted address",
          network::DescribeResult(literal));
    if (before.primaryDns == network::ANY_ADDRESS) {
        Skip("ResolveHostThrough", "the network has no DNS server");
        return;
    }
    auto started = std::chrono::steady_clock::now();
    network::Result found = network::ResolveHostThrough(before.primaryDns, "example.com", &address);
    if (found == network::Result::SUCCESS) {
        Check(address != network::ANY_ADDRESS, "ResolveHostThrough by a server",
              std::format("example.com is {} ({} ms)", network::FormatAddress(address), MillisecondsSince(started)));
        network::Result missing = network::ResolveHostThrough(before.primaryDns, "no-such-name.invalid", &address);
        Check(missing == network::Result::UNKNOWN_HOST, "ResolveHostThrough of a name that does not exist", network::DescribeResult(missing));
    } else {
        Skip("ResolveHostThrough by a server", std::format("example.com: {} (no DNS through xemu?)", network::DescribeResult(found)));
    }
    started = std::chrono::steady_clock::now();
    network::Result silent = network::ResolveHostThrough(first, "example.com", &address, std::chrono::milliseconds(1500));
    long long waited = MillisecondsSince(started);
    Check(silent != network::Result::SUCCESS && waited < 3000, "ResolveHostThrough a server that does not answer",
          std::format("{} after {} ms", network::DescribeResult(silent), waited));
}

void Relaunch()
{
    char path[256];
    static char data[xodk::title::LAUNCH_DATA_BYTES] = {};
    std::memcpy(data, SECOND_RUN_MARK, sizeof(SECOND_RUN_MARK));
    if (!xodk::title::GetImagePath(path, sizeof(path))) {
        Check(false, "relaunch", "no image path");
        return;
    }
    std::printf("network_sockets: relaunching %s with the network left running\n", path);
    Check(xodk::title::LaunchTitle(path, data), "relaunch", path);
}

bool IsSecondRun()
{
    const uint8_t *data = nullptr;
    if (xodk::title::GetLaunchData(&data) != xodk::title::LaunchKind::BY_TITLE || data == nullptr)
        return false;
    return std::memcmp(data, SECOND_RUN_MARK, sizeof(SECOND_RUN_MARK)) == 0;
}

}  // namespace

int main()
{
    bool secondRun = IsSecondRun();
    std::printf("network_sockets: starting (%s run)\n", secondRun ? "second" : "first");
    status::Start("network_sockets", secondRun ? 1 : 8);
    bool relaunch = false;
    if (!secondRun) {
        // The generator reads the path when it seeds, which the first name lookup or TLS use does. A title started from
        // a disc has no E: until it mounts one (the default seed file's folder would have).
        static_cast<void>(xodk::console::storage::MountHardDiskDrives());
        std::error_code error;
        std::filesystem::create_directories(RANDOM_SEED_FOLDER, error);
        std::remove(RANDOM_SEED_PATH);
        xodk_tls_set_random_seed_file(RANDOM_SEED_PATH);
    }
    if (secondRun) {
        TestStartAfterNetworkTitle();
    } else if (!TestStart()) {
        TestFailedStart();
    } else {
        TestDatagramsToNewAddress();
        if (!HostServersReachable())
            Skip("the PC's servers", std::format("host_servers.py does not answer at {}: the checks that need it skip", HOST_ADDRESS));
        status::Begin("standard sockets");
        TestPosixSockets();
        status::Begin("DNS servers");
        TestNameServers();
        status::Begin("Winsock names");
        TestWinsock();
        status::Begin("TLS");
        TestTls();
        status::Begin("RSA");
        TestRSA();
        status::Begin("cryptography speed");
        BenchmarkCryptography();
        relaunch = true;
    }
    std::printf("network_sockets: done (%s run), %d failed\n", secondRun ? "second" : "first", failures);
    status::Finish();
    if (relaunch)
        Relaunch();
    while (true)
        sleep(1);
}
