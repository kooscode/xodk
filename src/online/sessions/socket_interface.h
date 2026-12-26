// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// A title's ordinary sockets over the associations between consoles (online/sessions/peers.h). The network stack
// gets an interface of its own for the secure addresses, 0.x.y.z: what a socket sends to a secure address the stack
// routes to that interface as an IPv4 packet (RFC 791), and what arrives on an association the interface hands to the
// stack as one, with the association's secure address as its source. A title then binds, sends, receives, connects
// and accepts as on any other network; the address says which console it talks to.
//
// An association's packets carry no IP header and only part of a UDP (RFC 768) or TCP (RFC 9293) header: the ports,
// and for TCP the sequence and acknowledgement numbers, the data offset, the flags and the window; a segment's options
// travel as the first bytes of its data. The interface takes the rest off on the way out and puts it back on the way
// in, with the checksums the stack checks. One packet carries at most 1304 bytes, so a datagram longer than that is
// refused, and the interface's largest packet makes the stack's TCP use segments of 1304 bytes: an IP packet in
// fragments is never carried.
//
// A datagram or a connection to a console the title has not talked to yet starts the key exchange; what is sent
// until the exchange is over waits on the association, bounded for each socket as Peers::Send says. When an
// association is lost, the TCP connections through it are reset and later sends to its address find no route.
//
//     sessions::SocketInterface sockets(&peers, &stack);       // stack: the network stack's side (console_stack.h)
//     // the stack's interface calls sockets.SendPacket(packet) for each packet routed to 0.x.y.z
//
// SocketInterface has no thread and is called like the Peers it sits on. Not carried: packets with voice (the stack
// has no socket of that kind), and anything but UDP and TCP. Built for the PC as well, for the host tests
// (tests/online_sessions_host).

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include "online/sessions/peers.h"

namespace xodk::online::sessions {

// --- The interface's place in the stack

// The interface's own address, which sockets send from and receive at: no association's secure address has a zero
// counter, so none is 0.0.0.x.
inline constexpr SecureAddress INTERFACE_ADDRESS = {std::byte{0}, std::byte{0}, std::byte{0}, std::byte{1}};
// The addresses routed to the interface: every secure address.
inline constexpr std::array<std::byte, 4> INTERFACE_SUBNET_MASK = {std::byte{255}, std::byte{0}, std::byte{0}, std::byte{0}};

inline constexpr size_t IP_HEADER_BYTES = 20;
inline constexpr size_t UDP_HEADER_BYTES = 8;
inline constexpr size_t TCP_HEADER_BYTES = 20;
// The largest IP packet the interface carries: a TCP segment of a full packet's data behind the two headers. A stack
// told this size offers and sends segments of gateway::MAXIMUM_DATA_BYTES, options included.
inline constexpr size_t MAXIMUM_IP_PACKET_BYTES = IP_HEADER_BYTES + TCP_HEADER_BYTES + gateway::MAXIMUM_DATA_BYTES;

// --- IP packets and the packets of an association

// What a socket's IP packet becomes on an association.
struct SocketPacket {
    SecureAddress destination{};
    gateway::PacketContent content;  // its data points into the IP packet
};

// Reads an IPv4 packet a stack sends through the interface. INVALID_ARGUMENT for what an association cannot carry: a
// packet that is not IPv4, has IP options, is cut short or is neither UDP nor TCP. MESSAGE_TOO_LONG for more than
// gateway::MAXIMUM_DATA_BYTES of data (a TCP segment's options count as data) and for a fragment, which a stack makes
// only of a datagram longer than the interface's largest packet.
[[nodiscard]] Result ReadSocketPacket(std::span<const std::byte> ipPacket, SocketPacket *packet);

// The IPv4 packet for a packet that arrived on the association whose secure address is source: an IP header from
// source to INTERFACE_ADDRESS, then the UDP header (without a checksum, which UDP over IPv4 allows) or the TCP header
// (with its checksum) and the data. False, writing nothing, for a packet with voice or without ports, a TCP packet
// whose data offset does not lie inside its data, and an output shorter than the packet (MAXIMUM_IP_PACKET_BYTES
// always holds one). identification is the IP header's.
[[nodiscard]] bool BuildSocketPacket(const SecureAddress &source, const gateway::PacketContent &content, uint16_t identification,
                                     std::span<std::byte> output, size_t *size);

// --- The interface

// The network stack as the interface needs it.
class SocketStack {
public:
    virtual ~SocketStack() = default;

    // Takes an IPv4 packet addressed to INTERFACE_ADDRESS; ipPacket is valid during the call only.
    virtual void DeliverPacket(std::span<const std::byte> ipPacket) = 0;

    // Makes every TCP connection of the stack whose other end is remote fail as one the other end reset, by handing
    // SocketInterface::DeliverReset each one's ports and numbers. Called from inside the stack's own sending and
    // receiving too: a stack that cannot take a reset there resets as soon as it can.
    virtual void ResetConnections(const SecureAddress &remote) = 0;
};

class SocketInterface final : public PeerHandler {
public:
    // The Peers and the stack outlive the interface, which takes the Peers' packets until it is destroyed.
    SocketInterface(Peers *peers, SocketStack *stack);
    ~SocketInterface() override;
    SocketInterface(const SocketInterface &) = delete;
    SocketInterface &operator=(const SocketInterface &) = delete;

    // Sends an IPv4 packet the stack routed to the interface on the association its destination names: what
    // ReadSocketPacket refuses, then what Peers::Send answers (WOULD_BLOCK and NO_BUFFERS while an exchange runs,
    // HOST_UNREACHABLE for a lost association and for an address that names none). A stack sends a connection's
    // segment again and again while the interface refuses it, so a segment without a route also has the stack reset
    // its connections to that address: a connection to a console that is gone fails at once.
    [[nodiscard]] Result SendPacket(std::span<const std::byte> ipPacket);

    // Hands the stack a TCP reset from remote for one of its connections: the segment a stack takes as the other
    // end's reset carries the sequence number the connection expects next and acknowledges what it has sent.
    void DeliverReset(const SecureAddress &remote, uint16_t remotePort, uint16_t localPort, uint32_t expectedSequenceNumber,
                      uint32_t sentSequenceNumber);

    // For logs and tests.
    [[nodiscard]] uint32_t GetSentPacketCount() const;       // IP packets handed to an association
    [[nodiscard]] uint32_t GetRefusedPacketCount() const;    // IP packets no association took
    [[nodiscard]] uint32_t GetDeliveredPacketCount() const;  // IP packets handed to the stack, resets included
    [[nodiscard]] uint32_t GetDroppedPacketCount() const;    // association packets the stack has no socket kind for

    // PeerHandler
    void HandlePeerPacket(const SecureAddress &from, const gateway::OpenedPacket &packet) override;
    void HandlePeerLost(const SecureAddress &address) override;

private:
    Peers *peers;
    SocketStack *stack;
    uint16_t nextIdentification = 1;
    uint32_t sentPacketCount = 0;
    uint32_t refusedPacketCount = 0;
    uint32_t deliveredPacketCount = 0;
    uint32_t droppedPacketCount = 0;
    std::array<std::byte, MAXIMUM_IP_PACKET_BYTES> packetBuffer{};
};

}  // namespace xodk::online::sessions
