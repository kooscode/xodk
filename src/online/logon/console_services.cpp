// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// What a sign-in runs on, on the console (online/logon/logon.h): datagrams on UDP ports of the network's stack that
// can hand them over on the network's thread (network/stack_thread.h), name look-ups through the network area's
// resolver on a thread of their own, the kernel's clock, and the random generator of the network area's TLS. Console
// builds only.

#include "online/logon/logon.h"

#include <atomic>
#include <cstring>
#include <thread>
#include <xodk/network/sockets.hpp>
#include <xodk/network/tls.hpp>
#include "network/stack_thread.h"
#include "runtime/kernel/kernel.h"

namespace xodk::online::logon {

namespace {

network::Ipv4Address ToNetworkAddress(const IPv4Address &address)
{
    network::Ipv4Address converted;
    std::memcpy(converted.octets.data(), address.data(), address.size());
    return converted;
}

IPv4Address FromNetworkAddress(const network::Ipv4Address &address)
{
    IPv4Address converted;
    std::memcpy(converted.data(), address.octets.data(), converted.size());
    return converted;
}

}  // namespace

// --- Datagrams

// The two ports a sign-in sends from, each opened when it is first used. The gateway port's datagrams go to the
// arrival handler on the network's thread; what the handler leaves, and everything without one, waits in the port.
struct ConsoleTransport::Ports final : public network::DatagramReceiver {
    network::StackDatagramPort ticketPort;   // to the Kerberos servers
    network::StackDatagramPort gatewayPort;
    ArrivalHandler *handler = nullptr;

    // The port bound to localPort; null for a port that is neither of the two or cannot be opened. Called with the
    // network's lock held.
    [[nodiscard]] network::StackDatagramPort *Get(uint16_t localPort)
    {
        if (localPort != kerberos::CLIENT_PORT && localPort != gateway::GATEWAY_PORT)
            return nullptr;
        network::StackDatagramPort &port = localPort == kerberos::CLIENT_PORT ? ticketPort : gatewayPort;
        if (!port.IsOpen()) {
            if (!port.Open(localPort))
                return nullptr;
            if (localPort == gateway::GATEWAY_PORT)
                port.SetReceiver(this);
        }
        return &port;
    }

    [[nodiscard]] bool ReceiveDatagram(std::span<const std::byte> datagram, network::Endpoint from) override
    {
        return handler != nullptr && handler->HandleArrival(datagram, Endpoint{FromNetworkAddress(from.address), from.port});
    }
};

ConsoleTransport::ConsoleTransport() : ports(new Ports) {}

ConsoleTransport::~ConsoleTransport()
{
    delete ports;
}

void ConsoleTransport::SetArrivalHandler(ArrivalHandler *handler)
{
    network::StackLock lock;
    ports->handler = handler;
}

bool ConsoleTransport::IsNetworkReady()
{
    if (!network::IsStarted())
        return false;
    network::InterfaceAddresses addresses = network::GetAddresses();
    return addresses.linkUp && addresses.address != network::ANY_ADDRESS;
}

IPv4Address ConsoleTransport::GetLocalAddress()
{
    return FromNetworkAddress(network::GetAddresses().address);
}

std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> ConsoleTransport::GetEthernetAddress()
{
    network::InterfaceAddresses addresses = network::GetAddresses();
    std::array<std::byte, keys::ETHERNET_ADDRESS_BYTES> address;
    std::memcpy(address.data(), addresses.macAddress.data(), address.size());
    return address;
}

bool ConsoleTransport::Send(uint16_t localPort, const Endpoint &remote, std::span<const std::byte> datagram)
{
    network::StackLock lock;
    network::StackDatagramPort *port = ports->Get(localPort);
    return port != nullptr && port->Send(network::Endpoint{ToNetworkAddress(remote.address), remote.port}, datagram);
}

bool ConsoleTransport::Receive(uint16_t localPort, std::span<std::byte> buffer, size_t *size, Endpoint *from)
{
    network::StackLock lock;
    network::StackDatagramPort *port = ports->Get(localPort);
    network::Endpoint sender{};
    if (port == nullptr || !port->Receive(buffer, size, &sender))
        return false;
    *from = Endpoint{FromNetworkAddress(sender.address), sender.port};
    return true;
}

// --- Name look-ups

// The one look-up that runs at a time, on its thread.
struct ConsoleResolver::Lookup {
    std::thread worker;
    std::array<char, kerberos::HOST_NAME_BYTES> name{};
    bool started = false;
    // Written by the worker before it sets done.
    network::Result outcome = network::Result::FAILED;
    network::Ipv4Address address{};
    std::atomic<bool> done{false};
};

ConsoleResolver::ConsoleResolver() : lookup(new Lookup) {}

ConsoleResolver::ConsoleResolver(IPv4Address dnsServer) : lookup(new Lookup), dnsServer(dnsServer) {}

ConsoleResolver::~ConsoleResolver()
{
    if (lookup->worker.joinable())
        lookup->worker.join();
    delete lookup;
}

LookupState ConsoleResolver::Resolve(const char *hostName, HostAddresses *addresses)
{
    addresses->count = 0;
    if (std::strlen(hostName) >= lookup->name.size())
        return LookupState::FAILED;
    if (lookup->started) {
        if (!lookup->done.load())
            return LookupState::PENDING;
        lookup->worker.join();
        lookup->started = false;
        // The answer to another name is of no use: this name's look-up starts below.
        if (std::strcmp(lookup->name.data(), hostName) == 0) {
            if (lookup->outcome == network::Result::SUCCESS) {
                addresses->addresses[0] = FromNetworkAddress(lookup->address);
                addresses->count = 1;
                return LookupState::RESOLVED;
            }
            return lookup->outcome == network::Result::TIMED_OUT ? LookupState::TIMED_OUT : LookupState::FAILED;
        }
    }
    std::strcpy(lookup->name.data(), hostName);
    lookup->done.store(false);
    lookup->started = true;
    Lookup *running = lookup;
    network::Ipv4Address server = ToNetworkAddress(dnsServer);
    lookup->worker = std::thread([running, server]() {
        if (server == network::ANY_ADDRESS)
            running->outcome = network::ResolveHost(running->name.data(), &running->address);
        else
            running->outcome = network::ResolveHostThrough(server, running->name.data(), &running->address);
        running->done.store(true);
    });
    return LookupState::PENDING;
}

// --- The clock and random bytes

uint64_t ConsoleEnvironment::GetSystemTime()
{
    LARGE_INTEGER time;
    KeQuerySystemTime(&time);
    return static_cast<uint64_t>(time.QuadPart);
}

void ConsoleEnvironment::SetSystemTime(uint64_t fileTime)
{
    LARGE_INTEGER time;
    time.QuadPart = static_cast<LONGLONG>(fileTime);
    NtSetSystemTime(&time, nullptr);
}

void ConsoleEnvironment::FillRandom(std::span<std::byte> bytes)
{
    // A generator that cannot be seeded leaves the bytes as they are; the title's TLS would fail the same way.
    static_cast<void>(network::tls::GenerateRandom(bytes));
}

// The processor's time-stamp counter as the kernel converts it.
uint64_t ConsoleEnvironment::GetMicroseconds()
{
    uint64_t frequency = KeQueryPerformanceFrequency();
    uint64_t counter = KeQueryPerformanceCounter();
    // Whole seconds and the rest apart: the product of the counter and a million does not fit 64 bits for long.
    return counter / frequency * 1'000'000 + counter % frequency * 1'000'000 / frequency;
}

}  // namespace xodk::online::logon
