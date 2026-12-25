// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// The console's network stack under the consoles' sessions: the interface for secure addresses that makes a title's
// sockets travel over the associations (online/sessions/socket_interface.h), and the network's thread as the place
// where the sessions' datagrams are handled. Console builds only.
//
// Started, a ConsoleStack does three things on the network's thread (network/stack_thread.h):
//
//     datagrams       every datagram on the gateway's port is handed to the sign-in as it arrives, and the sign-in
//                     passes on what belongs to the consoles' sessions: a packet of a title's socket is opened and
//                     reaches the socket at once, a key exchange or a quality probe is answered at once, not at the
//                     title's next frame. Only a gateway's answer to a key exchange waits for the title's Update: its
//                     arithmetic is a sign-in's work
//     a step          after each datagram and five times a second, the associations and the quality measurements
//                     take a step (repeats, pulses, losses, paced replies); five times a second the sign-in's
//                     association is kept alive and the connections of ended associations are reset. None of it
//                     depends on the title's frames
//     the interface   0.0.0.1 with every secure address behind it: what a socket sends to 0.x.y.z goes out on that
//                     console's association, sealed on the thread that sends it
//
// All of it runs with the network's lock held, and so must everything else that touches the sign-in, the Peers, the
// Quality or a service client on them: a title's thread takes a network::StackLock around each such step.
//
//     sessions::ConsoleStack stack({&logon, &transport, &peers, &quality});
//     stack.Start();
//     // each frame:
//     {
//         network::StackLock lock;
//         logon::Milliseconds now = sessions::ConsoleStack::GetTime();
//         logon.Update(now);
//         peers.Update(now);
//         quality.Update(now);
//     }
//     // sockets to a secure address are used without the lock, like any other socket
//
// A thread that holds the lock must not call a socket function that can wait.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include "network/stack_thread.h"
#include "online/sessions/quality.h"
#include "online/sessions/socket_interface.h"

namespace xodk::online::sessions {

// What a ConsoleStack runs: all of it outlives the stack. quality may be null.
struct ConsoleStackParts {
    logon::Logon *logon = nullptr;
    logon::ConsoleTransport *transport = nullptr;
    Peers *peers = nullptr;
    Quality *quality = nullptr;
};

class ConsoleStack final : public SocketStack, private logon::ArrivalHandler, private network::PacketCarrier, private network::PeriodicCall {
public:
    // Takes the Peers' packets for the title's sockets until it is destroyed. Constructed and destroyed with the
    // network's lock held or without it; destroying it stops it.
    explicit ConsoleStack(const ConsoleStackParts &parts);
    ~ConsoleStack() override;
    ConsoleStack(const ConsoleStack &) = delete;
    ConsoleStack &operator=(const ConsoleStack &) = delete;

    // Adds the interface for secure addresses, takes the gateway port's datagrams and starts the steps. False when
    // the network is not started or the stack does not take the interface. Called with the lock or without it.
    [[nodiscard]] bool Start();
    void Stop();
    [[nodiscard]] bool IsStarted() const;

    // The time the datagrams and the steps on the network's thread are given: what a title passes to every Update on
    // the same objects.
    [[nodiscard]] static Milliseconds GetTime();

    [[nodiscard]] const SocketInterface &GetSockets() const;

    // For logs and tests.
    [[nodiscard]] uint32_t GetHandledDatagramCount() const;  // datagrams handled on the network's thread
    [[nodiscard]] uint32_t GetLeftDatagramCount() const;     // gateway responses left for the title's Update
    [[nodiscard]] uint32_t GetStepCount() const;             // steps taken on the network's thread
    [[nodiscard]] uint32_t GetRefusedDeliveryCount() const;  // packets for sockets the stack had no room for
    [[nodiscard]] uint32_t GetResetConnectionCount() const;  // connections reset for an ended association

    // SocketStack
    void DeliverPacket(std::span<const std::byte> ipPacket) override;
    void ResetConnections(const SecureAddress &remote) override;

private:
    // The addresses whose connections wait for their reset.
    static constexpr size_t MAXIMUM_PENDING_RESETS = MAXIMUM_PEER_ASSOCIATIONS;

    void Step(Milliseconds now);
    void ResetPendingConnections();

    // logon::ArrivalHandler
    [[nodiscard]] bool HandleArrival(std::span<const std::byte> datagram, const logon::Endpoint &from) override;
    // network::PacketCarrier
    [[nodiscard]] network::CarryResult CarryPacket(std::span<const std::byte> ipPacket) override;
    [[nodiscard]] bool HasDestination(network::Ipv4Address destination) override;
    // network::PeriodicCall
    void RunPeriodicCall() override;

    ConsoleStackParts parts;
    SocketInterface sockets;
    network::CarriedInterface interface;
    network::StackTimer timer;
    bool started = false;
    std::array<SecureAddress, MAXIMUM_PENDING_RESETS> pendingResets{};
    size_t pendingResetCount = 0;
    bool resetting = false;  // inside ResetPendingConnections: a packet for the stack is handled at once
    uint32_t handledDatagramCount = 0;
    uint32_t leftDatagramCount = 0;
    uint32_t stepCount = 0;
    uint32_t refusedDeliveryCount = 0;
    uint32_t resetConnectionCount = 0;
};

}  // namespace xodk::online::sessions
