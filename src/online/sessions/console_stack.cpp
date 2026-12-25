// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The console's network stack under the consoles' sessions ("online/sessions/console_stack.h"): the gateway port's
// datagrams and the sessions' steps on the network's thread, the interface for secure addresses, and the resets of a
// lost association's connections. Console builds only.

#include "online/sessions/console_stack.h"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace xodk::online::sessions {

namespace {

// How often the sessions and the sign-in's association take a step on the network's thread without a datagram: the
// period their repeats, pulses, pacing and time-outs are counted in.
constexpr std::chrono::milliseconds STEP_PERIOD{200};

// How many of the connections to one address are reset in one pass, and how many passes are made: a pass ends every
// connection it lists, so a second one finds only what the first had no room for.
constexpr size_t RESETS_PER_PASS = 16;
constexpr int RESET_PASSES = 4;

network::Ipv4Address ToNetworkAddress(const SecureAddress &address)
{
    network::Ipv4Address converted;
    std::memcpy(converted.octets.data(), address.data(), address.size());
    return converted;
}

}  // namespace

ConsoleStack::ConsoleStack(const ConsoleStackParts &parts) : parts(parts), sockets(parts.peers, this) {}

ConsoleStack::~ConsoleStack()
{
    Stop();
}

// --- Start and stop

bool ConsoleStack::Start()
{
    network::StackLock lock;
    if (started)
        return true;
    network::CarriedInterfaceSettings settings{};
    settings.address = ToNetworkAddress(INTERFACE_ADDRESS);
    settings.subnetMask = ToNetworkAddress(INTERFACE_SUBNET_MASK);
    settings.largestPacketBytes = MAXIMUM_IP_PACKET_BYTES;
    settings.largestDatagramBytes = gateway::MAXIMUM_DATA_BYTES;
    if (!interface.Add(settings, this))
        return false;
    parts.transport->SetArrivalHandler(this);
    timer.Start(this, STEP_PERIOD);
    started = true;
    return true;
}

void ConsoleStack::Stop()
{
    network::StackLock lock;
    if (!started)
        return;
    timer.Stop();
    parts.transport->SetArrivalHandler(nullptr);
    interface.Remove();
    pendingResetCount = 0;
    started = false;
}

bool ConsoleStack::IsStarted() const
{
    return started;
}

Milliseconds ConsoleStack::GetTime()
{
    return std::chrono::duration_cast<Milliseconds>(std::chrono::steady_clock::now().time_since_epoch());
}

const SocketInterface &ConsoleStack::GetSockets() const
{
    return sockets;
}

// --- On the network's thread

// The sessions take their step right after a datagram, so that what the datagram made due (the reply to a probe, the
// packets that waited for an exchange) leaves at once.
void ConsoleStack::Step(Milliseconds now)
{
    parts.peers->Update(now);
    if (parts.quality != nullptr)
        parts.quality->Update(now);
    stepCount++;
}

bool ConsoleStack::HandleArrival(std::span<const std::byte> datagram, const logon::Endpoint &from)
{
    if (logon::Logon::IsGatewayResponse(datagram)) {
        leftDatagramCount++;
        return false;
    }
    Milliseconds now = GetTime();
    parts.logon->HandleGatewayDatagram(datagram, from, now);
    Step(now);
    handledDatagramCount++;
    return true;
}

void ConsoleStack::RunPeriodicCall()
{
    Milliseconds now = GetTime();
    parts.logon->KeepAssociation(now);
    Step(now);
    ResetPendingConnections();
}

// --- The interface for secure addresses

network::CarryResult ConsoleStack::CarryPacket(std::span<const std::byte> ipPacket)
{
    switch (sockets.SendPacket(ipPacket)) {
    case Result::SUCCESS:
        return network::CarryResult::CARRIED;
    case Result::HOST_UNREACHABLE:
        return network::CarryResult::NO_ROUTE;
    case Result::WOULD_BLOCK:
        return network::CarryResult::WOULD_BLOCK;
    case Result::NO_BUFFERS:
        return network::CarryResult::NO_BUFFERS;
    default:
        break;
    }
    return network::CarryResult::REFUSED;
}

// A secure address has a destination while an association stands behind it, its exchange still under way included:
// one that is lost, and an address that names none, has no route, which a socket's connect then reports at once.
bool ConsoleStack::HasDestination(network::Ipv4Address destination)
{
    SecureAddress address;
    std::memcpy(address.data(), destination.octets.data(), address.size());
    return parts.peers->GetConnectStatus(address) != ConnectStatus::LOST;
}

void ConsoleStack::DeliverPacket(std::span<const std::byte> ipPacket)
{
    bool taken = resetting ? interface.DeliverPacketAtOnce(ipPacket) : interface.DeliverPacket(ipPacket);
    if (!taken)
        refusedDeliveryCount++;
}

// The resets wait for the periodic call, which stands outside every packet's handling: an association ends inside the
// handling of a datagram or of a socket's send, where the stack takes no packet for a connection. The call is made to
// come at once.
void ConsoleStack::ResetConnections(const SecureAddress &remote)
{
    if (!started)
        return;
    std::span<SecureAddress> pending = std::span(pendingResets).first(pendingResetCount);
    if (std::find(pending.begin(), pending.end(), remote) != pending.end() || pendingResetCount == pendingResets.size())
        return;
    pendingResets[pendingResetCount] = remote;
    pendingResetCount++;
    timer.Hurry();
}

// Each connection gets the reset that names the byte it expects next as the stack holds it at this moment, and the
// stack takes the reset before the next connection is looked at.
void ConsoleStack::ResetPendingConnections()
{
    resetting = true;
    for (size_t index = 0; index < pendingResetCount; index++) {
        const SecureAddress &remote = pendingResets[index];
        std::array<network::ConnectionEnd, RESETS_PER_PASS> ends;
        for (int pass = 0; pass < RESET_PASSES; pass++) {
            size_t count = std::min(interface.ListConnections(ToNetworkAddress(remote), ends), ends.size());
            if (count == 0)
                break;
            for (const network::ConnectionEnd &end : std::span(ends).first(count))
                sockets.DeliverReset(remote, end.remotePort, end.localPort, end.expectedSequenceNumber, end.sentSequenceNumber);
            resetConnectionCount += static_cast<uint32_t>(count);
        }
    }
    pendingResetCount = 0;
    resetting = false;
}

// --- For logs and tests

uint32_t ConsoleStack::GetHandledDatagramCount() const
{
    return handledDatagramCount;
}

uint32_t ConsoleStack::GetLeftDatagramCount() const
{
    return leftDatagramCount;
}

uint32_t ConsoleStack::GetStepCount() const
{
    return stepCount;
}

uint32_t ConsoleStack::GetRefusedDeliveryCount() const
{
    return refusedDeliveryCount;
}

uint32_t ConsoleStack::GetResetConnectionCount() const
{
    return resetConnectionCount;
}

}  // namespace xodk::online::sessions
